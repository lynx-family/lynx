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

#include "clay/lynx_adaptor/fragment_view_host.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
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

class NativePaintingContextClayRef final : public PaintingCtxPlatformRef {
 public:
  NativePaintingContextClayRef(
      std::shared_ptr<FragmentViewHost> views,
      std::shared_ptr<RecordedPageContext> page_context,
      std::unique_ptr<PlatformRendererFactory> factory,
      decltype(&NativePaintingCtxPlatformRef::Create) create_tree)
      : views_(std::move(views)),
        context_(std::make_shared<PlatformRendererClayContext>(page_context)),
        tree_(create_tree(
            factory
                ? std::move(factory)
                : std::make_unique<PlatformRendererClayFactory>(context_))) {}
  bool IsNativePaintingCtxPlatformRef() override { return Attached(); }
  NativePaintingCtxPlatformRef& Tree() const { return *tree_; }
  PaintingCtxPlatformRef& EventRef() const { return *tree_; }

  RecordedPageContext& page_context() const { return *context_->page; }
  bool Attached() const { return context_ && page_context().Attached(); }
  FragmentViewHost& Views() const { return *views_; }
  void FlushViews() { context_->Flush(views_->PlatformRef()); }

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

  void SetMounted(int id, bool mounted) { tree_->SetMounted(id, mounted); }
  void Shutdown() {
    tree_->Destroy();
    tree_.reset();
    views_->UnbindViews();
    views_.reset();
    context_.reset();
    components_.clear();
    std::lock_guard<std::mutex> guard(lock_);
    scheduled_.clear();
  }

  void RemovePaintingNode(int parent, int child, int index,
                          bool move) override {
    if (!Attached()) return;
    EventRef().RemovePaintingNode(parent, child, index, move);
    FlushViews();
  }
  void DestroyPaintingNode(int parent, int child, int index) override {
    if (!Attached()) return;
    if (auto it = components_.find(child); it != components_.end()) {
      const auto& view = it->second;
      ForgetComponent(child, view.generation);
      if (view.type != PlatformRendererType::kPage) {
        for (int id : page_context().DetachChildren(child))
          SetMounted(id, false);
        SetMounted(child, false);
        views_->PlatformRef().DestroyPaintingNode(-1, child, index);
      }
      components_.erase(it);
    }
    EventRef().DestroyPaintingNode(parent, child, index);
    FlushViews();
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
    views_->PlatformRef().UpdateNodeReadyPatching(std::move(ready),
                                                  std::move(removed), cache);
  }
  void RequestExternalMemoryReport(int64_t delay) override {
    if (Attached()) views_->PlatformRef().RequestExternalMemoryReport(delay);
  }
  void SetNeedMarkPaintEndTiming(const PipelineID& id) override {
    if (Attached()) views_->PlatformRef().SetNeedMarkPaintEndTiming(id);
  }
  void ApplyListScrollState(int32_t id, float x, float y, float width,
                            float height, bool managed) override {
    if (Attached())
      EventRef().ApplyListScrollState(id, x, y, width, height, managed);
  }
  void RequestPositionChangeCheck() override {
    if (Attached()) EventRef().RequestPositionChangeCheck();
  }
  void InsertListItemPaintingNode(int list, int child) override {
    if (!Attached()) return;
    views_->PlatformRef().InsertListItemPaintingNode(list, child);
    SetMounted(child, true);
  }
  void RemoveListItemPaintingNode(int list, int child) override {
    if (!Attached()) return;
    views_->PlatformRef().RemoveListItemPaintingNode(list, child);
    SetMounted(child, false);
  }
  void UpdateContentOffsetForListContainer(int32_t id, float size, float dx,
                                           float dy, bool initial,
                                           bool layout) override {
    if (!Attached()) return;
    views_->PlatformRef().UpdateContentOffsetForListContainer(id, size, dx, dy,
                                                              initial, layout);
  }
  void UpdateScrollInfo(int32_t id, bool smooth, float offset,
                        bool scrolling) override {
    if (!Attached()) return;
    views_->PlatformRef().UpdateScrollInfo(id, smooth, offset, scrolling);
  }
  void SetGestureDetectorState(int64_t id, int32_t gesture,
                               int32_t state) override {
    if (Attached())
      views_->PlatformRef().SetGestureDetectorState(id, gesture, state);
  }
  void UpdateEventInfo(bool touch) override {
    if (Attached()) EventRef().UpdateEventInfo(touch);
  }
  void SetTapSlop(const std::string& value) override {
    if (Attached()) EventRef().SetTapSlop(value);
  }
  void SetRawInputEnabled(bool enabled) override {
    if (Attached()) EventRef().SetRawInputEnabled(enabled);
  }
  void SetEventScreenWidth(float width) override {
    if (Attached()) EventRef().SetEventScreenWidth(width);
  }
  void SetPositionEventConfig(int rate) override {
    if (Attached()) EventRef().SetPositionEventConfig(rate);
  }
  void SetEventThroughConfig(bool enabled, bool inherit) override {
    if (Attached()) EventRef().SetEventThroughConfig(enabled, inherit);
  }
  void RequestInputFocus(int32_t id, bool focused,
                         const std::string& token) override {
    if (Attached()) EventRef().RequestInputFocus(id, focused, token);
  }

 private:
  std::shared_ptr<FragmentViewHost> views_;
  std::shared_ptr<PlatformRendererClayContext> context_;
  std::shared_ptr<NativePaintingCtxPlatformRef> tree_;
  std::unordered_map<int, ComponentState> components_;  // UI thread only.
  std::mutex lock_;
  uint64_t generation_ = 0;
  std::unordered_map<int, uint64_t> scheduled_;
};

class NativePaintingContextClay final : public PaintingCtxPlatformImpl,
                                        public NativePaintingContext {
 public:
  NativePaintingContextClay(
      std::shared_ptr<FragmentViewHost> views,
      std::unique_ptr<PlatformRendererFactory> factory,
      std::unique_ptr<TextLayoutImpl> text_layout,
      std::shared_ptr<RecordedPageContext> page_context,
      decltype(&NativePaintingCtxPlatformRef::Create) create_tree)
      : ref_(std::make_shared<NativePaintingContextClayRef>(
            std::move(views), std::move(page_context), std::move(factory),
            create_tree)) {
    platform_ref_ = ref_;
    text_layout_impl_ = std::move(text_layout);
  }

  ~NativePaintingContextClay() override {
    // The shell may already have stopped flushing UI operations at teardown.
    ref_->page_context().Detach();
    fml::TaskRunner::RunNowOrPostTask(ref_->page_context().GetUIRunner(),
                                      [ref = ref_] { ref->Shutdown(); });
  }

  NativePaintingContext* CastToNativeCtx() override { return this; }
  const gfx::PathImplFactory& GetPathImplFactory() const override {
    return paths_;
  }
  void FinishTasmOperation(const std::shared_ptr<PipelineOptions>&) override {}
  void SetUIOperationQueue(
      const std::shared_ptr<shell::UIOperationQueueInterface>& queue) override {
    queue_ = queue;
  }
  void Flush() override {
    if (queue_) queue_->Flush();
  }
  base::closure ExecuteOperationSafely(base::closure task) override {
    return BindPage([task = std::move(task)](auto&) mutable { task(); });
  }
  bool EnableUIOperationQueue() override { return true; }
  bool DefaultOverflowAlwaysVisible() override { return true; }
  bool NeedAnimationProps() override { return true; }
  void HandleValidate(int) override {}
  void UpdateTextBundle(int, intptr_t) override {}
  void DestroyTextBundle(int) override {}
  std::vector<float> getWindowSize(int) override { return {}; }
  std::vector<float> GetRectToWindow(int) override { return {}; }
  std::vector<float> getBoundingClientOrigin(int id) override {
    float position[2] = {};
    ref_->Views().GetAbsolutePosition(id, position);
    return {position[1], position[0]};
  }
  void SetKeyframes(fml::RefPtr<PropBundle> data) override {
    EnqueueRenderer([data = std::move(data)](auto& ref) {
      ref.Views().SetKeyframes(data);
    });
  }
  void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    EnqueueRenderer([child = options ? options->list_comp_id_ : 0,
                     parent = options ? options->list_id_ : 0](auto& ref) {
      ref.Views().FinishViewLayout(child, parent);
    });
  }
  void UpdatePlatformExtraBundle(int32_t id,
                                 PlatformExtraBundle* bundle) override {
    EnqueueView(ref_->Views().UpdateExtraData(id, bundle));
  }
  void InvokeUIMethod(int32_t id, const std::string& method,
                      fml::RefPtr<PropBundle> args,
                      int32_t callback_id) override {
    EnqueueView(
        ref_->Views().InvokeUIMethod(id, method, std::move(args), callback_id));
  }
  void EnqueueInvoke(int64_t id, const std::string& method,
                     const pub::Value& params,
                     const std::function<void(int32_t, const pub::Value&)>&
                         callback) override {
    EnqueueView(ref_->Views().PrepareInvoke(id, method, params, callback));
  }
  void StopExposure(const pub::Value& options) override {
    EnqueueView(ref_->Views().StopExposure(options));
  }
  void ResumeExposure() override {
    EnqueueRenderer([](auto& ref) { ref.Views().ResumeExposure(); });
  }
  void Invoke(int64_t id, const std::string& method, const pub::Value& params,
              const std::function<void(int32_t, const pub::Value&)>& callback)
      override {
    ref_->Views().PrepareInvoke(id, method, params, callback)();
  }
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override {
    return ref_->Views().GetTextInfo(content, info);
  }
  void getAbsolutePosition(int id, float* position) override {
    ref_->Views().GetAbsolutePosition(id, position);
  }
  void OnFirstMeaningfulLayout() override {
    ref_->Views().OnFirstMeaningfulLayout();
  }
  std::vector<float> GetRectToLynxView(int64_t id) override {
    return ref_->Views().GetRectToLynxView(id);
  }
  std::vector<float> ScrollBy(int64_t id, float x, float y) override {
    return ref_->Views().ScrollBy(id, x, y);
  }
  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override {
    ref_->Views().ConsumeGesture(id, gesture, params);
  }
  int32_t GetTagInfo(const std::string& tag) override {
    return ref_->Views().GetTagInfo(tag);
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
    EnqueueRenderer([id, type, data, config, generation](auto& ref) {
      ref.Tree().CreatePlatformRenderer(id, type, data, config);
      if (generation) ref.RegisterComponent(id, generation, type);
    });
  }

  void CreatePlatformExtendedRenderer(
      int id, const base::String& tag, const fml::RefPtr<PropBundle>& data,
      const PlatformRendererInitConfig& config) override {
    const auto generation = ScheduleClayView(id, tag, data);
    EnqueueRenderer([id, tag, data, config, generation](auto& ref) {
      ref.Tree().CreatePlatformExtendedRenderer(id, tag, data, config);
      ref.RegisterComponent(id, generation);
    });
  }

  void CreatePaintingNode(int id, const std::string& tag,
                          const fml::RefPtr<PropBundle>& data, bool flatten,
                          bool async, uint32_t index) override {
    const auto generation = ref_->ScheduleComponent(id);
    EnqueueRenderer([id, tag, data, flatten, generation](auto& ref) {
      ref.Views().CreateView(id, tag, data, flatten);
      ref.RegisterComponent(id, generation);
    });
  }

  void UpdatePaintingNode(int id, bool flatten,
                          const fml::RefPtr<PropBundle>& data) override {
    bool has_view = ref_->IsComponent(id);
    EnqueueRenderer(
        [id, flatten, data, has_view,
         props = has_view && data ? data->ShallowCopy() : nullptr](auto& ref) {
          if (has_view) ref.Views().UpdateView(id, props, flatten);
          ref.Tree().UpdateAttributes(id, data);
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
    EnqueueRenderer(
        [id, x, y, width, height, padding, margin, border,
         has_view = ref_->IsComponent(id), has_sticky = sticky != nullptr,
         sticky_edges = CopyEdges(sticky), display_none](auto& ref) {
          if (has_view) {
            ref.Views().LayoutView(
                id, x, y, width, height, padding.data(), margin.data(),
                has_sticky ? sticky_edges.data() : nullptr, display_none);
          }
          ref.Tree().UpdateLayoutMetrics(id, x, y, width, height,
                                         padding.data(), margin.data(),
                                         border.data());
        });
  }

  void UpdatePlatformEventBundle(int id, PlatformEventBundle bundle) override {
    EnqueueRenderer([id, bundle = std::move(bundle)](auto& ref) mutable {
      ref.Tree().UpdatePlatformEventBundle(id, std::move(bundle));
    });
  }
  void UpdateTextEventTargetRanges(
      int id, std::vector<PlatformTextEventTargetRange> ranges) override {
    EnqueueRenderer([id, ranges = std::move(ranges)](auto& ref) mutable {
      ref.Tree().UpdateTextEventTargetRanges(id, std::move(ranges));
    });
  }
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

  bool IsFlatten(base::MoveOnlyClosure<bool, bool>) override { return false; }

 private:
  template <typename Operation>
  base::closure BindPage(Operation operation) const {
    return [page = std::weak_ptr<NativePaintingContextClayRef>(ref_),
            operation = std::move(operation)]() mutable {
      auto ref = page.lock();
      if (ref && ref->Attached()) {
        operation(*ref);
      }
    };
  }

  template <typename Operation>
  void EnqueueRenderer(Operation operation) {
    auto task = BindPage(std::move(operation));
    if (queue_) {
      queue_->Enqueue(std::move(task));
    } else {
      task();
    }
  }

  void EnqueueView(base::closure task) {
    EnqueueRenderer([task = std::move(task)](auto&) mutable { task(); });
  }

  uint64_t ScheduleClayView(int id, const base::String& tag,
                            const fml::RefPtr<PropBundle>& data) {
    // Clay consumes animation and transition properties in SetAttribute.
    // Give it a copy-on-write bundle so the renderer sees the original.
    const auto generation = ref_->ScheduleComponent(id);
    EnqueueRenderer([id, name = tag.str(),
                     props = data ? data->ShallowCopy() : nullptr](auto& ref) {
      ref.Views().CreateView(id, name, props, false);
    });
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
    EnqueueRenderer([id, list = std::move(list)](auto& ref) mutable {
      ref.Tree().UpdateDisplayList(id, std::move(list));
      ref.FlushViews();
    });
  }
  void EnqueueDisplayLists(DisplayListUpdateBatch batch) override {
    for (auto& update : batch) {
      RecordContent(update.display_list);
    }
    EnqueueRenderer([batch = std::move(batch)](auto& ref) mutable {
      ref.Tree().UpdateDisplayLists(std::move(batch));
      ref.FlushViews();
    });
  }
  void EnqueueReconstructEventTargetTreeRecursively() override {
    EnqueueRenderer(
        [](auto& ref) { ref.Tree().ReconstructEventTargetTreeRecursively(); });
  }

  std::shared_ptr<NativePaintingContextClayRef> ref_;
  std::shared_ptr<shell::UIOperationQueueInterface> queue_;
  PathFactory paths_;
};

}  // namespace

std::unique_ptr<PaintingCtxPlatformImpl> CreateNativePaintingContextClay(
    std::shared_ptr<FragmentViewHost> views,
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::unique_ptr<TextLayoutImpl> text_layout,
    std::shared_ptr<RecordedPageContext> page_context,
    decltype(&NativePaintingCtxPlatformRef::Create) create_tree) {
  return std::make_unique<NativePaintingContextClay>(
      std::move(views), std::move(renderer_factory), std::move(text_layout),
      std::move(page_context), create_tree);
}

}  // namespace lynx::tasm
