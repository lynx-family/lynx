// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/fragment_view_host.h"

#include <cmath>
#include <list>
#include <string>
#include <utility>

#include "clay/lynx_adaptor/base_def.h"
#include "clay/lynx_adaptor/clay_value.h"
#include "clay/lynx_adaptor/perf_controller_clay.h"
#include "clay/lynx_adaptor/platform_extra_bundle_clay.h"
#include "clay/lynx_adaptor/platform_node_tag_resolver.h"
#include "clay/lynx_adaptor/prop_bundle_impl.h"
#include "clay/lynx_adaptor/value_converter.h"
#include "clay/public/ui_component_delegate.h"
#include "clay/public/value.h"
#include "clay/ui/common/value_utils.h"
#include "clay/ui/component/base_view.h"
#include "clay/ui/component/list/lynx_list_data.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/lynx_module/type_utils.h"
#include "clay/ui/shadow/text_render.h"
#include "core/public/lynx_engine_proxy.h"
#include "core/public/lynx_runtime_proxy.h"
#include "core/renderer/css/css_property_id.h"

namespace lynx {

namespace {

float MaybeRoundLayoutMetric(float value) {
#if defined(OS_MAC) || defined(OS_WIN)
  return std::roundf(value);
#else
  return value;
#endif
}

[[maybe_unused]] void ConvertListData(const lynx::tasm::ListData& origin,
                                      clay::LynxListData* res) {
  FML_DCHECK(res);
  for (const std::string& name : origin.GetViewTypeNames()) {
    res->PushViewType(name.c_str());
  }

  res->SetNewArch(origin.GetNewArch());
  res->SetDiffable(origin.GetDiffable());
  res->SetFullSpan(origin.GetFullSpan());
  res->SetStickyTop(origin.GetStickyTop());
  res->SetStickyBottom(origin.GetStickyBottom());
  res->SetInsertions(origin.GetInsertions());
  res->SetRemovals(origin.GetRemovals());
  res->SetUpdateFrom(origin.GetUpdateFrom());
  res->SetUpdateTo(origin.GetUpdateTo());
  res->SetMoveFrom(origin.GetMoveFrom());
  res->SetMoveTo(origin.GetMoveTo());
}

}  // namespace

namespace tasm {
namespace {

class FragmentViewHostImpl final : public FragmentViewHost,
                                   public PaintingCtxPlatformRef,
                                   public clay::UIComponentDelegate {
 public:
  PaintingCtxPlatformRef& PlatformRef() override { return *this; }
  explicit FragmentViewHostImpl(clay::ViewContext* context)
      : view_context_(context) {
    view_context_->SetUIComponentDelegate(this);
  }
  void BindProxies(const std::shared_ptr<shell::ListEngineProxy>& list,
                   const std::shared_ptr<shell::LynxEngineProxy>& engine,
                   const std::shared_ptr<shell::LynxRuntimeProxy>& runtime,
                   const std::shared_ptr<PerfControllerClay>& perf) override {
    SetListEngineProxy(list);
    engine_proxy_ = engine;
    runtime_proxy_ = runtime;
    perf_controller_ = perf;
    view_context_->SetPipelineTimingDelegate(perf);
    view_context_->SetScrollFluencyMonitorDelegate(perf);
    perf->SetUITaskRunner(view_context_->GetUITaskRunner());
  }

  void UnbindViews() override {
    // A newer painting context may already own the reused page.
    if (view_context_->GetPageView() &&
        view_context_->GetPageView()->GetUIComponentDelegate() == this) {
      view_context_->SetUIComponentDelegate(nullptr);
      view_context_->ResetPageView();
    }
  }

  void CreateView(int id, const std::string& tag,
                  const fml::RefPtr<PropBundle>& props, bool flatten) override {
    view_context_->CreateView(id, ResolveClayPlatformNodeTag(tag, props.get()));
    if (!flatten) view_context_->SetRepaintBoundary(id, true);
    ApplyProperties(id, props.get(), true);
  }

  void UpdateView(int id, const fml::RefPtr<PropBundle>& props,
                  bool flatten) override {
    ApplyProperties(id, props.get(), false);
    view_context_->SetRepaintBoundary(id, !flatten);
  }

  void LayoutView(int id, float left, float top, float width, float height,
                  const float* padding, const float* margin,
                  const float* sticky, bool hidden) override {
    view_context_->SetMargins(id, margin[0], margin[1], margin[2], margin[3]);
    view_context_->SetBounds(
        id, MaybeRoundLayoutMetric(left), MaybeRoundLayoutMetric(top),
        MaybeRoundLayoutMetric(width), MaybeRoundLayoutMetric(height));
    view_context_->SetPaddings(id, MaybeRoundLayoutMetric(padding[0]),
                               MaybeRoundLayoutMetric(padding[1]),
                               MaybeRoundLayoutMetric(padding[2]),
                               MaybeRoundLayoutMetric(padding[3]));
    if (auto* view = view_context_->FindViewByViewId(id))
      view->SetDisplayNone(hidden);
    view_context_->UpdateSticky(id, sticky);
  }

  void FinishViewLayout(int child, int parent) override {
    view_context_->FinishLayoutOperation(child, parent);
  }

  void SetKeyframes(fml::RefPtr<PropBundle> data) override {
    auto pdr = static_cast<PropBundleImpl*>(data.get());
    const auto& map = pdr->map();
    bool handled = false;

    auto remove_iter = map.find("removeKeyframe");
    if (remove_iter != map.end() && remove_iter->second.IsString()) {
      view_context_->RemoveKeyframe(remove_iter->second.GetString());
      handled = true;
    }

    auto keyframes_iter = map.find("keyframes");
    if (keyframes_iter != map.end()) {
      view_context_->SetKeyframes(keyframes_iter->second);
      handled = true;
    }

    if (!handled) {
      FML_DLOG(ERROR) << "SetKeyframes data not found";
    }
  }

  base::closure UpdateExtraData(int32_t id,
                                PlatformExtraBundle* bundle) override {
    return
        [view_context = view_context_, id,
         platform_bundle =
             reinterpret_cast<PlatformExtraBundleClay*>(bundle)->GetBundle()] {
          view_context->UpdateExtraData(id, platform_bundle.get());
        };
  }

  base::closure InvokeUIMethod(int32_t id, const std::string& method,
                               fml::RefPtr<PropBundle> args,
                               int32_t callback_id) override {
    return [view_context = view_context_, runtime_proxy = runtime_proxy_,
            args = std::move(args), id, method = method, callback_id]() {
      clay::LynxModuleValues values;
      auto prob = static_cast<lynx::PropBundleImpl*>(args.get());
      for (auto& it : prob->mutable_map()) {
        values.names.push_back(it.first);
        values.values.push_back(std::move(it.second));
      }
      view_context->InvokeUIMethod(
          id, method, values,
          [runtime_proxy, callback_id](clay::LynxUIMethodResult code,
                                       clay::Value data) {
            clay::Value::Map map;
            map.emplace("code", clay::Value(static_cast<int>(code)));
            map.emplace("data", std::move(data));
            runtime_proxy->CallJSApiCallbackWithValue(
                callback_id,
                std::make_unique<ClayValue>(clay::Value(std::move(map))));
          });
    };
  }

  base::closure PrepareInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback)
      override {
    clay::LynxModuleValues values;
    auto map = ValueConverter::CreateClayValue(params);
    if (map.IsMap()) {
      for (auto& [key, val] : map.GetMap()) {
        values.names.push_back(key);
        values.values.push_back(std::move(val));
      }
    }
    return [view_context = view_context_, id, method,
            values = std::move(values), callback]() mutable {
      view_context->InvokeUIMethod(
          id, method, values,
          [callback](clay::LynxUIMethodResult code, clay::Value data) {
            callback(static_cast<int>(code), ClayValue(std::move(data)));
          });
    };
  }

  base::closure StopExposure(const pub::Value& options) override {
    auto opts = ValueConverter::CreateClayValue(options);
    bool send_event = true;
    if (opts.IsMap()) {
      send_event = SafeGetBool(FindMapItem(opts.GetMap(), "sendEvent"), true);
    }
    return [view_context = view_context_, send_event] {
      view_context->StopExposure(send_event);
    };
  }

  void ResumeExposure() override { view_context_->ResumeExposure(); }

  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override {
    auto rk_info = ValueConverter::CreateClayValue(info);
    auto* page_view = view_context_ ? view_context_->GetPageView() : nullptr;
    auto result =
        clay::TextRender::GetTextInfo(content.c_str(), rk_info, page_view);
    return std::make_unique<ClayValue>(std::move(result));
  }

  void GetAbsolutePosition(int id, float* position) override {
    view_context_->GetAbsolutePosition(id, position[0], position[1]);
  }

  void OnFirstMeaningfulLayout() override {
    view_context_->OnFirstMeaningfulLayout();
  }

  std::vector<float> GetRectToLynxView(int64_t id) override {
    return view_context_->GetRectToLynxView(id);
  }

  std::vector<float> ScrollBy(int64_t id, float width, float height) override {
    if (auto* view = view_context_->FindViewByViewId(id)) {
      return view->ScrollBy(width, height);
    }
    return {0, 0, width, height};
  }

  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override {
    auto clay_params = ValueConverter::CreateClayValue(params);
    view_context_->ConsumeGesture(id, gesture, clay_params);
  }

  int32_t GetTagInfo(const std::string& tag) override {
    return view_context_->GetTagInfo(tag);
  }

  void InsertPaintingNode(int parent, int child, int index) override {
    view_context_->AddView(child, parent, index);
  }

  void RemovePaintingNode(int parent, int child, int index,
                          bool is_move) override {
    view_context_->RemoveView(child, parent, is_move);
  }

  void DestroyPaintingNode(int parent, int child, int index) override {
    view_context_->RemoveView(child, parent);
    view_context_->DestroyView(child);
  }

  void UpdateScrollInfo(int32_t container_id, bool smooth,
                        float estimated_offset, bool scrolling) override {
    view_context_->UpdateScrollInfo(container_id, smooth, estimated_offset,
                                    scrolling);
  }

  void UpdateNodeReadyPatching(
      std::vector<int32_t> ready_ids, std::vector<int32_t> remove_ids,
      bool should_cache_external_memory_candidates) override {
    view_context_->UpdateNodeReadyPatching(
        std::move(ready_ids), std::move(remove_ids),
        should_cache_external_memory_candidates);
  }

  void RequestExternalMemoryReport(int64_t delay_ms) override {
    view_context_->RequestExternalMemoryReport(delay_ms);
  }

  void InsertListItemPaintingNode(int list_sign, int child_sign) override {
    view_context_->InsertListItemPaintingNode(list_sign, child_sign);
  }

  void RemoveListItemPaintingNode(int list_sign, int child_sign) override {
    view_context_->RemoveListItemPaintingNode(list_sign, child_sign);
  }

  void UpdateContentOffsetForListContainer(int32_t container_id,
                                           float content_size, float delta_x,
                                           float delta_y,
                                           bool is_init_scroll_offset,
                                           bool from_layout) override {
    view_context_->UpdateContentOffsetForListContainer(
        container_id, content_size, delta_x, delta_y);
  }

  void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id) override {
    if (perf_controller_) {
      perf_controller_->SetNeedMarkPaintEndTiming(pipeline_id);
    }
  }

  void SetGestureDetectorState(int64_t id, int32_t gesture_id,
                               int32_t state) override {
    view_context_->SetGestureDetectorState(id, gesture_id, state);
  }

 private:
  void ApplyProperties(int id, PropBundle* bundle, bool creating) {
    auto* props = static_cast<PropBundleImpl*>(bundle);
    if (props) {
      if (creating) {
        for (const auto& event : props->event_handlers()) {
          view_context_->AddEventProp(id, event.c_str());
        }
      }
      if (!props->map().empty() || props->GestureDetectorMap()) {
        auto& values = props->mutable_map();
        view_context_->BeforeSetAttribute(id, values);
        auto take = [&values](const char* key) {
          auto it = values.find(key);
          if (it == values.end()) return clay::Value{};
          auto value = std::move(it->second);
          values.erase(it);
          return value;
        };
        // Install transitions before changing an existing view, or after its
        // initial values when creating a view. Animations are applied last.
        if (!creating) {
          auto it = values.find(kPropertyNameTransition);
          if (it != values.end()) {
            view_context_->SetAttribute(id, it->first.c_str(), it->second);
            values.erase(it);
          }
        }
        auto transition = take(kPropertyNameTransition);
        auto animation = take(kPropertyNameAnimation);
        for (auto& [key, value] : values) {
          view_context_->SetAttribute(id, key.c_str(), value);
        }
        if (transition.IsArray())
          view_context_->SetAttribute(id, kPropertyNameTransition, transition);
        if (animation.IsArray())
          view_context_->SetAttribute(id, kPropertyNameAnimation, animation);
        if (props->GestureDetectorMap())
          view_context_->SetGestureDetectorMap(id,
                                               *props->GestureDetectorMap());
      }
    }
    view_context_->DidUpdateAttributes(id);
  }

  clay::LynxListData* OnListGetData(int view_id) override {
#ifndef ENABLE_CLAY_LITE
    lynx::tasm::ListData list_data = engine_proxy_->GetListData(view_id);
    clay::LynxListData* res = new clay::LynxListData(
        static_cast<int>(list_data.GetViewTypeNames().size()));
    ConvertListData(list_data, res);
    return res;
#else
    return nullptr;
#endif
  }

  int OnObtainChild(int view_id, int index, int operation_id) override {
    return engine_proxy_->ObtainListChild(view_id, static_cast<uint32_t>(index),
                                          operation_id, false);
  }

  void OnRecycleChild(int view_id, int child_id) override {
    engine_proxy_->RecycleListChild(view_id, child_id);
  }

  void OnCreateAddChild(int view_id, int index, int operation_id) override {
    engine_proxy_->RenderListChild(view_id, static_cast<uint32_t>(index),
                                   operation_id);
  }

  void OnUpdateChild(int parent_id, int to_update_id, int target_index,
                     int64_t operation_id) override {
    engine_proxy_->UpdateListChild(
        parent_id, static_cast<uint32_t>(to_update_id),
        static_cast<uint32_t>(target_index), operation_id);
  }

  void OnScrollByListContainer(int view_id, float offset_x, float offset_y,
                               float original_x, float original_y) override {
    engine_proxy_->ScrollByListContainer(view_id, offset_x, offset_y,
                                         original_x, original_y);
  }

  void OnScrollToPosition(int view_id, int position, float offset, int align,
                          bool smooth) override {
    engine_proxy_->ScrollToPosition(view_id, position, offset, align, smooth);
  }

  void OnScrollStopped(int view_id) override {
    engine_proxy_->ScrollStopped(view_id);
  }

  bool OnEnableRasterAnimation() override {
    return engine_proxy_->EnableRasterAnimation();
  }

  std::list<int32_t> GetAncestorElements(int32_t tag) override {
    return engine_proxy_->GetAncestorElements(tag);
  }

  clay::ViewContext* const view_context_;
  std::shared_ptr<shell::LynxEngineProxy> engine_proxy_;
  std::shared_ptr<shell::LynxRuntimeProxy> runtime_proxy_;
  std::shared_ptr<PerfControllerClay> perf_controller_;
};

}  // namespace

std::shared_ptr<FragmentViewHost> CreateFragmentViewHost(
    clay::ViewContext* context) {
  return std::make_shared<FragmentViewHostImpl>(context);
}

}  // namespace tasm
}  // namespace lynx
