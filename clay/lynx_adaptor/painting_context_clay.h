// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_PAINTING_CONTEXT_CLAY_H_
#define CLAY_LYNX_ADAPTOR_PAINTING_CONTEXT_CLAY_H_

#include <cstdint>
#if ENABLE_CLAY_INSPECTOR
#include <functional>
#include <utility>
#endif
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#if ENABLE_CLAY_INSPECTOR
#include "clay/lynx_adaptor/compositing_frame_request.h"
#endif
#include "clay/public/clay.h"
#include "clay/public/ui_component_delegate.h"
#include "core/public/lynx_engine_proxy.h"
#include "core/public/lynx_runtime_proxy.h"
#include "core/public/painting_ctx_platform_impl.h"

namespace clay {
class ViewContext;
}

namespace lynx {
namespace tasm {

class RecordedPageContext;
class PerfControllerClay;

class PaintingContextClayRef : public PaintingCtxPlatformRef {
 public:
  explicit PaintingContextClayRef(clay::ViewContext* view_context)
      : view_context_(view_context) {}
  ~PaintingContextClayRef() override = default;

  void InsertPaintingNode(int parent, int child, int index) override;
  void RemovePaintingNode(int parent, int child, int index,
                          bool is_move) override;
  void DestroyPaintingNode(int parent, int child, int index) override;
  void UpdateScrollInfo(int32_t container_id, bool smooth,
                        float estimated_offset, bool scrolling) override;
  void UpdateNodeReadyPatching(
      std::vector<int32_t> ready_ids, std::vector<int32_t> remove_ids,
      bool should_cache_external_memory_candidates) override;
  void RequestExternalMemoryReport(int64_t delay_ms) override;
  void InsertListItemPaintingNode(int list_sign, int child_sign) override;
  void RemoveListItemPaintingNode(int list_sign, int child_sign) override;
  void UpdateContentOffsetForListContainer(int32_t container_id,
                                           float content_size, float delta_x,
                                           float delta_y,
                                           bool is_init_scroll_offset,
                                           bool from_layout) override;
  void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id) override;
  void SetGestureDetectorState(int64_t id, int32_t gesture_id,
                               int32_t state) override;
  void SetPerfController(const std::shared_ptr<PerfControllerClay>& collector);

#if ENABLE_CLAY_INSPECTOR
  void BindCompositingSource(std::weak_ptr<clay::ViewContext> context,
                             std::function<std::string()> host_query) {
    frame_request_ = {};
    inspector_context_ = std::move(context);
    host_query_ = std::move(host_query);
  }
  bool SetPaintOverlay(PaintOverlay overlay, bool enabled) override;
  std::string QueryCompositing(CompositingQuery query,
                               uint64_t layer_id) override;
#endif

 private:
#if ENABLE_CLAY_INSPECTOR
  CompositingFrameRequest frame_request_;
  std::weak_ptr<clay::ViewContext> inspector_context_;
  std::function<std::string()> host_query_;
#endif
  clay::ViewContext* view_context_ = nullptr;
  std::shared_ptr<PerfControllerClay> perf_controller_;
};

// Stable contract for the integration layer that shares Clay view operations
// without exposing the concrete ClayViewOperations implementation.
class ClayComponentOperations {
 public:
  virtual ~ClayComponentOperations() = default;
  virtual void UnbindViews() = 0;
  virtual std::shared_ptr<PaintingCtxPlatformRef> ViewRef() const = 0;
  virtual std::shared_ptr<RecordedPageContext> CreateRecordedPageContext() = 0;
  virtual void SetEngineProxy(
      const std::shared_ptr<shell::LynxEngineProxy>& engine_proxy) = 0;
  virtual void SetRuntimeProxy(
      const std::shared_ptr<shell::LynxRuntimeProxy>& runtime_proxy) = 0;
  virtual void SetListEngineProxy(
      const std::shared_ptr<shell::ListEngineProxy>& list_engine_proxy) = 0;
  virtual void SetPerfController(
      const std::shared_ptr<PerfControllerClay>& perf_controller) = 0;

  virtual base::closure CreateView(int id, const std::string& tag,
                                   const fml::RefPtr<PropBundle>& data,
                                   bool flatten, bool async,
                                   uint32_t index) = 0;
  virtual base::closure UpdateView(int id, bool flatten,
                                   const fml::RefPtr<PropBundle>& data) = 0;
  virtual base::closure LayoutView(int id, float x, float y, float width,
                                   float height, const float* paddings,
                                   const float* margins, const float* borders,
                                   const float* bounds, const float* sticky,
                                   float max_height, uint32_t index,
                                   bool display_none) = 0;
  virtual base::closure SetKeyframes(fml::RefPtr<PropBundle> data) = 0;
  virtual base::closure FinishViewLayout(
      const std::shared_ptr<PipelineOptions>& options) = 0;
  virtual base::closure UpdateExtraData(int32_t id,
                                        PlatformExtraBundle* bundle) = 0;
  virtual base::closure InvokeUIMethod(int32_t id, const std::string& method,
                                       fml::RefPtr<PropBundle> args,
                                       int32_t callback_id) = 0;
  virtual base::closure PrepareInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback) = 0;
  virtual base::closure StopExposure(const pub::Value& options) = 0;
  virtual base::closure ResumeExposure() = 0;
  virtual void Invoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback) = 0;
  virtual std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                                  const pub::Value& info) = 0;
  virtual void GetAbsolutePosition(int id, float* position) = 0;
  virtual void OnFirstMeaningfulLayout() = 0;
  virtual std::vector<float> GetRectToLynxView(int64_t id) = 0;
  virtual std::vector<float> ScrollBy(int64_t id, float x, float y) = 0;
  virtual void ConsumeGesture(int64_t id, int32_t gesture,
                              const pub::Value& params) = 0;
  virtual int32_t GetTagInfo(const std::string& tag) = 0;
#if ENABLE_CLAY_INSPECTOR
  virtual void BindCompositingSource(
      std::weak_ptr<clay::ViewContext> context,
      std::function<std::string()> host_query) = 0;
#endif
};

class ClayViewOperations final : public ClayComponentOperations,
                                 public clay::UIComponentDelegate {
 public:
  explicit ClayViewOperations(clay::ViewContext* view_context);
  void UnbindViews() override;
  std::shared_ptr<PaintingCtxPlatformRef> ViewRef() const override {
    return ref_;
  }
  PaintingContextClayRef& ClayRef() const { return *ref_; }
  std::shared_ptr<RecordedPageContext> CreateRecordedPageContext() override;
  void SetEngineProxy(
      const std::shared_ptr<shell::LynxEngineProxy>& engine_proxy) override {
    engine_proxy_ = engine_proxy;
  }
  void SetRuntimeProxy(
      const std::shared_ptr<shell::LynxRuntimeProxy>& runtime_proxy) override {
    runtime_proxy_ = runtime_proxy;
  }
  void SetListEngineProxy(const std::shared_ptr<shell::ListEngineProxy>&
                              list_engine_proxy) override {
    clay::UIComponentDelegate::SetListEngineProxy(list_engine_proxy);
  }
  void SetPerfController(
      const std::shared_ptr<PerfControllerClay>& perf_controller) override {
    ref_->SetPerfController(perf_controller);
  }

  base::closure CreateView(int id, const std::string& tag,
                           const fml::RefPtr<PropBundle>& data, bool flatten,
                           bool async, uint32_t index) override;
  base::closure UpdateView(int id, bool flatten,
                           const fml::RefPtr<PropBundle>& data) override;
  base::closure LayoutView(int id, float x, float y, float width, float height,
                           const float* paddings, const float* margins,
                           const float* borders, const float* bounds,
                           const float* sticky, float max_height,
                           uint32_t index, bool display_none) override;
  base::closure SetKeyframes(fml::RefPtr<PropBundle> data) override;
  base::closure FinishViewLayout(
      const std::shared_ptr<PipelineOptions>& options) override;
  base::closure UpdateExtraData(int32_t id,
                                PlatformExtraBundle* bundle) override;
  base::closure InvokeUIMethod(int32_t id, const std::string& method,
                               fml::RefPtr<PropBundle> args,
                               int32_t callback_id) override;
  base::closure PrepareInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback) override;
  base::closure StopExposure(const pub::Value& options) override;
  base::closure ResumeExposure() override;
  void Invoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback) override;
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override;
  void GetAbsolutePosition(int id, float* position) override;
  void OnFirstMeaningfulLayout() override;
  std::vector<float> GetRectToLynxView(int64_t id) override;
  std::vector<float> ScrollBy(int64_t id, float x, float y) override;
  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override;
  int32_t GetTagInfo(const std::string& tag) override;
#if ENABLE_CLAY_INSPECTOR
  void BindCompositingSource(std::weak_ptr<clay::ViewContext> context,
                             std::function<std::string()> host_query) override {
    ref_->BindCompositingSource(std::move(context), std::move(host_query));
  }
#endif

 private:
  std::shared_ptr<PaintingContextClayRef> ref_;
  static void SetAttribute(clay::ViewContext* view_context, int sign,
                           PropBundle* attributes, bool init);

  // clay::UIComponentDelegate
  clay::LynxListData* OnListGetData(int view_id) override;
  int OnObtainChild(int view_id, int index, int operation_id) override;
  void OnRecycleChild(int view_id, int child_id) override;
  void OnCreateAddChild(int view_id, int index, int operation_id) override;
  void OnUpdateChild(int parent_id, int to_update_id, int target_index,
                     int64_t operation_id) override;
  void OnScrollByListContainer(int view_id, float offset_x, float offset_y,
                               float original_x, float original_y) override;
  void OnScrollToPosition(int view_id, int position, float offset, int align,
                          bool smooth) override;
  void OnScrollStopped(int view_id) override;
  bool OnEnableRasterAnimation() override;
  std::list<int32_t> GetAncestorElements(int32_t tag) override;

  clay::ViewContext* view_context_ = nullptr;
  std::shared_ptr<shell::LynxEngineProxy> engine_proxy_ = nullptr;
  std::shared_ptr<shell::LynxRuntimeProxy> runtime_proxy_ = nullptr;
};

// Both page modes use the same view commands. Only the page context owns
// scheduling; its component operations have no queue or renderer tree.
template <typename ViewOperations = ClayViewOperations>
class PaintingContextClay : public PaintingCtxPlatformImpl {
 public:
  explicit PaintingContextClay(clay::ViewContext* view_context)
      : PaintingContextClay(std::make_shared<ViewOperations>(view_context)) {}
  explicit PaintingContextClay(std::shared_ptr<ViewOperations> components)
      : components_(std::move(components)) {
    platform_ref_ = components_->ViewRef();
  }
  ~PaintingContextClay() override {
    if (components_) {
      components_->UnbindViews();
    }
  }
  void SetPlatformRef(std::shared_ptr<PaintingCtxPlatformRef> platform_ref) {
    platform_ref_ = std::move(platform_ref);
  }

  void SetUIOperationQueue(
      const std::shared_ptr<shell::UIOperationQueueInterface>& queue) override {
    view_queue_ = queue;
  }
  void Flush() override { view_queue_->Flush(); }
  bool EnableUIOperationQueue() override { return true; }
  bool DefaultOverflowAlwaysVisible() override { return true; }
  bool NeedAnimationProps() override { return true; }
  bool IsFlatten(base::MoveOnlyClosure<bool, bool> func) override {
    return func && func(true);
  }
  void HandleValidate(int) override {}
  void FinishTasmOperation(const std::shared_ptr<PipelineOptions>&) override {}
  std::vector<float> getWindowSize(int) override { return {}; }
  std::vector<float> GetRectToWindow(int) override { return {}; }
  std::vector<float> getBoundingClientOrigin(int id) override {
    float position[2] = {};
    components_->GetAbsolutePosition(id, position);
    return {position[1], position[0]};
  }
  void CreatePaintingNode(int id, const std::string& tag,
                          const fml::RefPtr<PropBundle>& data, bool flatten,
                          bool async, uint32_t index) override {
    Enqueue(components_->CreateView(id, tag, data, flatten, async, index));
  }
  void UpdatePaintingNode(int id, bool flatten,
                          const fml::RefPtr<PropBundle>& data) override {
    Enqueue(components_->UpdateView(id, flatten, data));
  }
  void UpdateLayout(int id, float x, float y, float width, float height,
                    const float* paddings, const float* margins,
                    const float* borders, const float* bounds,
                    const float* sticky, float max_height, uint32_t index,
                    bool display_none) override {
    Enqueue(components_->LayoutView(id, x, y, width, height, paddings, margins,
                                    borders, bounds, sticky, max_height, index,
                                    display_none));
  }
  void SetKeyframes(fml::RefPtr<PropBundle> data) override {
    Enqueue(components_->SetKeyframes(std::move(data)));
  }
  void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    Enqueue(components_->FinishViewLayout(options));
  }
  void UpdatePlatformExtraBundle(int32_t id,
                                 PlatformExtraBundle* bundle) override {
    Enqueue(components_->UpdateExtraData(id, bundle));
  }
  void InvokeUIMethod(int32_t id, const std::string& method,
                      fml::RefPtr<PropBundle> args,
                      int32_t callback_id) override {
    Enqueue(
        components_->InvokeUIMethod(id, method, std::move(args), callback_id));
  }
  void EnqueueInvoke(int64_t id, const std::string& method,
                     const pub::Value& params,
                     const std::function<void(int32_t, const pub::Value&)>&
                         callback) override {
    Enqueue(components_->PrepareInvoke(id, method, params, callback));
  }
  void StopExposure(const pub::Value& options) override {
    Enqueue(components_->StopExposure(options));
  }
  void ResumeExposure() override { Enqueue(components_->ResumeExposure()); }
  void Invoke(int64_t id, const std::string& method, const pub::Value& params,
              const std::function<void(int32_t, const pub::Value&)>& callback)
      override {
    components_->Invoke(id, method, params, callback);
  }
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override {
    return components_->GetTextInfo(content, info);
  }
  void getAbsolutePosition(int id, float* position) override {
    components_->GetAbsolutePosition(id, position);
  }
  void OnFirstMeaningfulLayout() override {
    components_->OnFirstMeaningfulLayout();
  }
  std::vector<float> GetRectToLynxView(int64_t id) override {
    return components_->GetRectToLynxView(id);
  }
  std::vector<float> ScrollBy(int64_t id, float x, float y) override {
    return components_->ScrollBy(id, x, y);
  }
  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override {
    components_->ConsumeGesture(id, gesture, params);
  }
  int32_t GetTagInfo(const std::string& tag) override {
    return components_->GetTagInfo(tag);
  }

 protected:
  std::shared_ptr<ViewOperations> components_;

 private:
  void Enqueue(base::closure task) {
    if (view_queue_)
      view_queue_->Enqueue(std::move(task));
    else
      task();
  }
  std::shared_ptr<shell::UIOperationQueueInterface> view_queue_;
};

}  // namespace tasm
}  // namespace lynx

// C entry points used by the separately linked integration module. Concrete
// ClayViewOperations methods stay private to libclay.so.
extern "C" {
CLAY_EXPORT lynx::tasm::ClayComponentOperations* ClayCreateComponentOperations(
    clay::ViewContext* view_context);
CLAY_EXPORT void ClayDestroyComponentOperations(
    lynx::tasm::ClayComponentOperations* operations);
}

#endif  // CLAY_LYNX_ADAPTOR_PAINTING_CONTEXT_CLAY_H_
