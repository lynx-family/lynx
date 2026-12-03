// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore positionchange

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"

#include <arkui/native_node_napi.h>
#include <deviceinfo.h>
#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/debug/lynx_assert.h"
#include "base/include/float_comparison.h"
#include "base/include/fml/time/time_delta.h"
#include "base/include/platform/harmony/napi_util.h"
#include "base/include/timer/time_utils.h"
#include "base/trace/native/trace_event.h"
#include "core/base/harmony/harmony_function_loader.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/base/harmony/napi_convert_helper.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/services/fluency/fluency_tracer.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/touch_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/gesture/arena/gesture_arena_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/lynx_image_config.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/native_node_content.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/js_ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_flatten_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_frame.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_list.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_new_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_root.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_scroll.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_text.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_view.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_ui_helper.h"

namespace lynx {
namespace tasm {
namespace harmony {

namespace {
using PostFrameCallback = int32_t (*)(ArkUI_ContextHandle, void*,
                                      void (*)(uint64_t, uint32_t, void*));

PostFrameCallback GetPostFrameCallback() {
  static const auto callback = []() {
    auto* handle =
        base::harmony::GetSharedObjectHandler(base::harmony::kAceNdkSoName);
    return handle ? reinterpret_cast<PostFrameCallback>(
                        dlsym(handle, "OH_ArkUI_PostFrameCallback"))
                  : nullptr;
  }();
  return callback;
}
}  // namespace

struct UIOwner::DrawEndTimingFrameState {
  explicit DrawEndTimingFrameState(std::weak_ptr<LynxContext> context)
      : context(std::move(context)) {}

  std::weak_ptr<LynxContext> context;
  std::vector<tasm::PipelineID> pending_pipeline_ids;
};

struct UIOwner::PositionChangeDispatchState {
  explicit PositionChangeDispatchState(UIOwner* owner) : owner(owner) {}

  UIOwner* owner;
  bool pending{false};
};

namespace {

void FailAnimationFrameRequest(napi_env env,
                               UIOwner::AnimationFrameCallback callback) {
  napi_value exception;
  napi_get_and_clear_last_exception(env, &exception);
  if (callback) {
    callback(std::nullopt);
  }
}

napi_value OnAnimationFrame(napi_env env, napi_callback_info info) {
  DCHECK(base::UIThread::GetRunner()->RunsTasksOnCurrentThread());
  size_t argc = 1;
  napi_value argv[1];
  void* data = nullptr;
  if (napi_get_cb_info(env, info, &argc, argv, nullptr, &data) != napi_ok ||
      !data) {
    return nullptr;
  }
  auto callback =
      std::move(*static_cast<UIOwner::AnimationFrameCallback*>(data));
  if (!callback) {
    return nullptr;
  }
  int64_t frame_start_time;
  if (argc == 1 &&
      napi_get_value_int64(env, argv[0], &frame_start_time) == napi_ok &&
      frame_start_time > 0) {
    callback(frame_start_time);
  } else {
    FailAnimationFrameRequest(env, std::move(callback));
  }
  return nullptr;
}

}  // namespace

ImageService* UIOwner::image_service = nullptr;

bool UIOwner::RequestRootFocus(int32_t sign, bool focused) {
  if (Destroyed() || (focused && !event_dispatcher_->InputWindowFocused())) {
    return false;
  }
  auto* root = FindUIBySign(sign);
  while (root && !root->RootNode()) root = root->Parent();
  if (!root || (focused &&
                (!event_dispatcher_->IsRawInputEventRootActive(root->Sign()) ||
                 (root->IsRoot() &&
                  !static_cast<UIRoot*>(root)->IsAttachedToViewTree())))) {
    return false;
  }
  auto* node = root->IsRoot() ? static_cast<UIRoot*>(root)->GetProxyNode()
                              : root->RootNode();
  auto& manager = NodeManager::Instance();
  if (focused) {
    manager.SetAttributeWithNumberValue(node, NODE_FOCUSABLE, 1);
    if (OH_GetSdkApiVersion() >= 15) {
      using RequestFocus = int32_t (*)(ArkUI_NodeHandle);
      static auto request_focus = reinterpret_cast<RequestFocus>(dlsym(
          base::harmony::GetSharedObjectHandler(base::harmony::kAceNdkSoName),
          "OH_ArkUI_FocusRequest"));
      if (request_focus) return request_focus(node) == 0;
    }
  }
  ArkUI_NumberValue value{.i32 = focused ? 1 : 0};
  ArkUI_AttributeItem item{.value = &value, .size = 1};
  return manager.SetAttribute(node, NODE_FOCUS_STATUS, &item) &&
         (manager.GetAttribute<int32_t>(node, NODE_FOCUS_STATUS) != 0) ==
             focused;
}

napi_value UIOwner::Init(napi_env env, napi_value exports) {
#define DECLARE_NAPI_FUNCTION(name, func) \
  {(name), nullptr, (func), nullptr, nullptr, nullptr, napi_default, nullptr}

  napi_property_descriptor properties[] = {
      DECLARE_NAPI_FUNCTION("attachPageRoot", AttachPageRoot),
      DECLARE_NAPI_FUNCTION("getId", GetId),
      DECLARE_NAPI_FUNCTION("destroy", Destroy),
      DECLARE_NAPI_FUNCTION("requestLayout", RequestLayout),
      DECLARE_NAPI_FUNCTION("keyboardStatusChanged", KeyboardStatusChanged),

      DECLARE_NAPI_FUNCTION("canConsumeTouchEvent", CanConsumeTouchEvent),
      DECLARE_NAPI_FUNCTION("canConsumeTouchEventAtRoot",
                            CanConsumeTouchEventAtRoot),
      DECLARE_NAPI_FUNCTION("updateRootTarget", UpdateRootTarget),
      DECLARE_NAPI_FUNCTION("onEnterForeground", OnEnterForeground),
      DECLARE_NAPI_FUNCTION("onEnterBackground", OnEnterBackground),
      DECLARE_NAPI_FUNCTION("onWindowFocusChanged", OnWindowFocusChanged),
      DECLARE_NAPI_FUNCTION("setLynxImageConfig", SetLynxImageConfig),
  };
#undef DECLARE_NAPI_FUNCTION

  napi_value cons;
  napi_define_class(env, "UIOwner", NAPI_AUTO_LENGTH, Constructor, nullptr,
                    sizeof(properties) / sizeof(properties[0]), properties,
                    &cons);

  napi_set_named_property(env, exports, "UIOwner", cons);
  return exports;
}

UIBase* UIOwner::CreateJSUI(int sign, const std::string& tag) {
  if (!env_) {
    return nullptr;
  }
  base::NapiHandleScope scope(env_);
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_CREATE_JS_UI, "tag", tag);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value create = base::NapiUtil::GetReferenceNapiValue(env_, js_create_);
  if (!js_recv || !create) {
    return nullptr;
  }
  size_t argc = 3;
  /**
   * 0 - context ptr array
   * 1 - tag string
   * 2 - sign int
   */
  napi_value argv[argc];
  argv[0] = base::NapiUtil::CreatePtrArray(
      env_, reinterpret_cast<uintptr_t>(context_.get()));

  napi_create_string_latin1(env_, tag.data(), NAPI_AUTO_LENGTH, &argv[1]);
  napi_create_int32(env_, sign, &argv[2]);

  napi_value result;
  napi_call_function(env_, js_recv, create, argc, argv, &result);
  napi_valuetype type;
  napi_typeof(env_, result, &type);
  if (type == napi_undefined) {
    return nullptr;
  }
  JSUIBase* node{nullptr};
  napi_unwrap(env_, result, reinterpret_cast<void**>(&node));
  return node;
}

void UIOwner::CreateUI(int sign, const std::string& tag,
                       PropBundleHarmony* painting_data, uint32_t node_index,
                       std::shared_ptr<LynxRendererContext> renderer_context) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_CREATE_UI + tag);
  UIBase* ui = nullptr;
  static bool enable_new_image = LynxEnv::GetInstance().EnableHarmonyNewImage();
  if ((tag == "image" || tag == "origin-image" || tag == "inline-image" ||
       tag == "x-inline-image") &&
      enable_new_image && image_service) {
    ui = UINewImage::Make(context_.get(), sign, tag);
  } else if ((tag == "image") && (painting_data->Contains("autoplay") ||
                                  painting_data->Contains("loop-count"))) {
    ui = UIFlattenImage::Make(context_.get(), sign, tag);
  } else if ((tag == "x-overlay-ng" || tag == "overlay") &&
             context_->GetEnableHarmonyNewOverlay()) {
    ui = CreateJSUI(sign, tag);
  } else if (auto* node_info = context_->GetNodeInfo(tag);
             node_info && node_info->ui_creator) {
    ui = node_info->ui_creator(context_.get(), sign, tag);
  } else if (tag == "page") {
    ui = Root();
  } else {
    ui = CreateJSUI(sign, tag);
  }

  if (ui == nullptr) {
    LYNX_ERROR(error::E_EXCEPTION_PLATFORM,
               "Failed to create UI for unregistered tag: " + tag,
               "Register a native behavior for this tag before using it.");
    ui = UIView::Make(context_.get(), sign, tag);
  }

  bool is_root_ui = ui->IsRoot();
  ui_holder_[sign] = is_root_ui ? root_ : std::shared_ptr<UIBase>(ui);
  if (ui->IsInvalidationObserver()) {
    ++invalidation_observer_count_;
  }
  if (is_root_ui) {
    root_ui_created_ = true;
  }
  if (ui->NeedWindowStateChangeEvent()) {
    window_state_listeners_.insert(ui);
  }
  if (is_root_ui && attach_lynx_page_ui_callback_) {
    attach_lynx_page_ui_callback_(ui);
  }
  if (renderer_context != nullptr && ui->Node() != nullptr) {
    ui->AttachFragmentLayerRenderer(std::move(renderer_context), sign);
  }
  UpdateComponentIdMap(ui, painting_data);
  ui->UpdateProps(painting_data);
  const auto& events = painting_data->GetEvents();
  if (events) {
    ui->SetEvents(events.value());
  }
  if (painting_data->Contains("animation")) {
    ui->SetAnimation(painting_data->GetProps().at("animation"));
  }

  const auto& gestures = painting_data->GetGestureDetectors();
  if (gestures) {
    ui->SetGestureDetectors(gestures.value());
  }
  MarkHasUIOperationsBottomUp(ui);

  // XXX: Move the tag to builder's map to static map or gperf.
}

UIBase* UIOwner::CreateFragmentLayerRootHost(int sign) {
  if (context_ == nullptr) {
    return nullptr;
  }
  auto* root = Root();
  ui_holder_[sign] = root_;
  if (!root_ui_created_) {
    root_ui_created_ = true;
    if (attach_lynx_page_ui_callback_) {
      attach_lynx_page_ui_callback_(root);
    }
  }
  return root;
}

UIBase* UIOwner::CreateFragmentLayerHost(int sign) {
  if (context_ == nullptr) {
    return nullptr;
  }
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    return it->second.get();
  }
  auto host =
      std::shared_ptr<UIBase>(UIView::Make(context_.get(), sign, "view"));
  auto* result = host.get();
  ui_holder_[sign] = std::move(host);
  MarkHasUIOperationsBottomUp(result);
  return result;
}

void UIOwner::InsertUI(int parent, int child, int index) {
  const auto& parent_it = ui_holder_.find(parent);
  if (parent_it == ui_holder_.end()) {
    return;
  }
  const auto& child_it = ui_holder_.find(child);
  if (child_it == ui_holder_.end()) {
    return;
  }
  auto parent_ui = parent_it->second;
  auto child_ui = child_it->second;
  MarkHasUIOperations(parent_ui.get());
  parent_ui->AddChild(child_ui.get(), index);
  // AddChild may reject the child. Color attached nodes before the node-ready
  // batch collects their observers.
  if (HasInvalidationObservers() && child_ui->Parent() == parent_ui.get()) {
    UpdateInvalidationObserver(child_ui.get(),
                               parent_ui->IsInvalidationObserver()
                                   ? parent_ui->Sign()
                                   : parent_ui->GetInvalidationObserverSign());
  }
}

void UIOwner::RemoveUI(int parent, int child, int index, bool is_move) {
  const auto& child_it = ui_holder_.find(child);
  if (child_it == ui_holder_.end()) {
    return;
  }
  UIBase* ui = child_it->second.get();
  if (HasInvalidationObservers()) {
    // The removed UI may be destroyed before the node-ready batch is processed.
    QueueInvalidationObserver(ui->GetInvalidationObserverSign());
    if (!is_move) {
      UpdateInvalidationObserver(ui, -1);
    }
  }
  MarkHasUIOperationsBottomUp(ui);
  ui->RemoveFromParent();
}

void UIOwner::UpdateUI(int sign, PropBundleHarmony* props) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_UPDATE_UI);
  if (const auto& it = ui_holder_.find(sign); it != ui_holder_.end()) {
    UIBase* ui = it->second.get();
    UpdateComponentIdMap(ui, props);

    ui->UpdateProps(props);
    MarkHasUIOperations(ui);
    const auto& events = props->GetEvents();
    if (events) {
      ui->SetEvents(events.value());
    }
    const auto& gestures = props->GetGestureDetectors();
    if (gestures) {
      ui->SetGestureDetectors(gestures.value());
    }
    if (props->Contains("animation")) {
      ui->SetAnimation(props->GetProps().at("animation"));
    }

    ui_observer_->NotifyUIPropsChange();
  }
}

void UIOwner::DestroyUI(int parent, int child, int index) {
  const auto& child_it = ui_holder_.find(child);
  if (child_it == ui_holder_.end()) {
    return;
  }
  UIBase* ui = child_it->second.get();
  MarkHasUIOperationsBottomUp(ui);
  if (enable_fiber_target_only_destroy_) {
    // Fiber may move descendants after their former parent is destroyed. Keep
    // those descendants alive in the holder, but detach every direct child so
    // neither the C++ tree nor the ArkUI tree retains the destroyed target.
    for (auto* direct_child : ui->Children()) {
      direct_child->RemoveFromParent();
    }
    DestroyTarget(ui);
    return;
  }
  DestroySubTree(ui);
}

void UIOwner::OnNodeReady(int sign) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    auto* ui = it->second.get();
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_ON_NODE_READY,
                [ui](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_debug_annotations("tag", ui->Tag());
                });
    ui->OnNodeReady();
  }
}

void UIOwner::OnNodeReload(int sign) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    // Complete reload even when no properties or layout changed.
    MarkHasUIOperations(it->second.get());
    it->second->OnNodeReload();
  }
}

void UIOwner::OnNodeRemoved(int sign) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    OnNodeRemovedRecursively(it->second.get());
  }
}

void UIOwner::UpdateNodeReadyPatching(
    const std::vector<int32_t>& ready_ids,
    const std::vector<int32_t>& remove_ids,
    bool should_cache_external_memory_candidates) {
  if (should_cache_external_memory_candidates) {
    external_memory_report_candidate_ids_.insert(remove_ids.begin(),
                                                 remove_ids.end());
  }
  if (HasInvalidationObservers()) {
    // Collect ready nodes before platform callbacks can change the UI tree.
    for (int32_t id : ready_ids) {
      if (auto* ui = FindUIBySign(id)) {
        QueueInvalidationObserver(ui->GetInvalidationObserverSign());
      }
    }
  }
  for (int32_t id : ready_ids) {
    OnNodeReady(id);
  }
  for (int32_t id : remove_ids) {
    OnNodeRemoved(id);
  }
  if (HasInvalidationObservers()) {
    FlushInvalidationObservers();
  }
}

void UIOwner::UpdateInvalidationObserver(UIBase* ui, int observer_sign) {
  // Moving an observer preserves its subtree. Ordinary nodes only recolor
  // descendants when their observing ancestor changes.
  if (ui->IsInvalidationObserver() ||
      ui->GetInvalidationObserverSign() == observer_sign) {
    return;
  }
  std::vector<UIBase*> pending{ui};
  while (!pending.empty()) {
    auto* node = pending.back();
    pending.pop_back();
    node->SetInvalidationObserverSign(observer_sign);
    const auto& children = node->ChildrenRef();
    pending.insert(pending.end(), children.begin(), children.end());
  }
}

void UIOwner::QueueInvalidationObserver(int observer_sign) {
  if (destroyed_ || !HasInvalidationObservers() || observer_sign < 0) {
    return;
  }
  pending_invalidation_observers_.insert(observer_sign);
}

void UIOwner::NotifyInvalidationObserver(int observer_sign) {
  if (destroyed_ || !HasInvalidationObservers() || observer_sign < 0) {
    return;
  }
  auto it = ui_holder_.find(observer_sign);
  if (it == ui_holder_.end()) {
    return;
  }
  // Asynchronous image updates do not consume the pending node-ready batch.
  auto observer = it->second;
  observer->OnDescendantInvalidated();
}

void UIOwner::FlushInvalidationObservers() {
  if (pending_invalidation_observers_.empty()) {
    return;
  }
  // Clear the pending batch before dispatch so callbacks cannot erase new work.
  std::unordered_set<int> pending = std::move(pending_invalidation_observers_);
  pending_invalidation_observers_.clear();
  for (int observer_sign : pending) {
    NotifyInvalidationObserver(observer_sign);
  }
}

ExternalMemorySnapshot UIOwner::GetExternalMemorySnapshot() {
  ExternalMemorySnapshot snapshot;
  for (const auto& entry : ui_holder_) {
    if (entry.second != nullptr) {
      snapshot.total_size += entry.second->GetMemoryUsageBytes();
    }
  }
  // Keep candidates for the lifetime of their holder entries. Parented
  // candidates may belong to a detached candidate subtree, so skip them
  // without discarding them. Prune candidates whose holder entries are gone.
  for (auto candidate_it = external_memory_report_candidate_ids_.begin();
       candidate_it != external_memory_report_candidate_ids_.end();) {
    const auto ui = ui_holder_.find(*candidate_it);
    if (ui == ui_holder_.end() || ui->second == nullptr) {
      candidate_it = external_memory_report_candidate_ids_.erase(candidate_it);
      continue;
    }
    if (ui->second->Parent() != nullptr) {
      ++candidate_it;
      continue;
    }
    snapshot.garbage_size +=
        GetExternalMemoryUsageRecursively(ui->second.get());
    ++candidate_it;
  }
  return snapshot;
}

int64_t UIOwner::GetExternalMemoryUsageRecursively(UIBase* root) const {
  int64_t size = root->GetMemoryUsageBytes();
  for (UIBase* child : root->Children()) {
    size += GetExternalMemoryUsageRecursively(child);
  }
  return size;
}

void UIOwner::OnNodeRemovedRecursively(UIBase* root) {
  if (!root) {
    return;
  }
  root->OnNodeRemoved();
  for (auto* child : root->Children()) {
    OnNodeRemovedRecursively(child);
  }
}

void UIOwner::DestroySubTree(UIBase* root) {
  for (auto* child : root->Children()) {
    DestroySubTree(child);
  }
  DestroyTarget(root);
}

void UIOwner::DestroyTarget(UIBase* target) {
  if (target == root_.get()) {
    root_ui_created_ = false;
  }
  if (gesture_arena_manager_) {
    gesture_arena_manager_->RemoveUnifiedMember(target->Sign());
  }
  target->OnDestroy();
  target->RemoveFromParent();
  if (target != root_.get()) {
    target->DestroyForegroundFilter();
  }
  AddOrRemoveUIFromExclusiveSet(target->Sign(), false);
  ResetKeyboardAvoidingTargetIfNeeded(target->Sign());
  keyboard_event_observers_.erase(target->Sign());
  if (target->NeedWindowStateChangeEvent()) {
    window_state_listeners_.erase(target);
  }
  external_memory_report_candidate_ids_.erase(target->Sign());
  UpdatePositionChangeListener(target->Sign(), false);
  if (target->IsInvalidationObserver()) {
    --invalidation_observer_count_;
    pending_invalidation_observers_.erase(target->Sign());
    if (!HasInvalidationObservers()) {
      pending_invalidation_observers_.clear();
    }
  }
  ui_holder_.erase(target->Sign());
}

UIRoot* UIOwner::Root() {
  if (!root_) {
    root_ = std::shared_ptr<UIBase>(UIRoot::Make(context_.get(), 10, "page"));
    if (!position_change_listeners_.empty()) {
      reinterpret_cast<UIRoot*>(root_.get())
          ->SetPositionChangeObservationEnabled(true);
    }
  }
  return reinterpret_cast<UIRoot*>(root_.get());
}

void UIOwner::CreateNodeContent(UIBase* ui) const {
  if (!env_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value create =
      base::NapiUtil::GetReferenceNapiValue(env_, js_create_node_content_);
  if (!js_recv || !create) {
    return;
  }
  size_t argc = 0;

  napi_value node_content{nullptr};
  napi_call_function(env_, js_recv, create, argc, nullptr, &node_content);
  NativeNodeContent* node;
  napi_unwrap(env_, node_content, reinterpret_cast<void**>(&node));
  ui->AttachToNodeContent(node);
}

napi_value UIOwner::CreateForegroundFilterHost(float radius_px,
                                               int32_t stack_id) const {
  if (destroyed_) {
    return nullptr;
  }
  napi_value host = nullptr;
  napi_value args[2];
  if (napi_create_double(env_, radius_px, &args[0]) != napi_ok ||
      napi_create_int32(env_, stack_id, &args[1]) != napi_ok) {
    return nullptr;
  }
  napi_valuetype type;
  if (base::NapiUtil::InvokeJsMethod(env_, js_this_,
                                     "createForegroundFilterHost", 2, args,
                                     &host) != napi_ok ||
      napi_typeof(env_, host, &type) != napi_ok || type != napi_object) {
    return nullptr;
  }
  return host;
}

napi_value UIOwner::CreateFrameHost(napi_value native_frame, int sign) const {
  if (!env_ || !js_create_frame_host_ || destroyed_) {
    return nullptr;
  }
  napi_value argv[2];
  argv[0] = native_frame;
  napi_create_int32(env_, sign, &argv[1]);
  napi_value js_host = nullptr;
  if (base::NapiUtil::InvokeJsMethod(env_, js_this_, js_create_frame_host_, 2,
                                     argv, &js_host) != napi_ok) {
    return nullptr;
  }
  return js_host;
}

void UIOwner::UpdateLayout(int sign, float left, float top, float width,
                           float height, const float* paddings,
                           const float* margins, const float* sticky,
                           float max_height, uint32_t node_index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_UPDATE_LAYOUT);
  if (const auto& it = ui_holder_.find(sign); it != ui_holder_.end()) {
    UIBase* ui = it->second.get();
    ui->UpdateLayout(left, top, width, height, paddings, margins, sticky,
                     max_height, node_index);
    ui->UpdateSticky(sticky);
    ui_observer_->NotifyUILayout();
    MarkHasUIOperationsBottomUp(ui);
  }
}

void UIOwner::OnLayoutFinish(int32_t component_id, int64_t operation_id) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_ON_LAYOUT_FINISH);

  for (const auto& layout_changed_node : layout_changed_nodes_) {
    const auto ui = layout_changed_node.second.lock();
    if (ui != nullptr) {
      ui->FinishLayoutOperation();
    }
  }
  layout_changed_nodes_.clear();

  NotifyIntrinsicContentSizeChangedIfNeeded();
  RequestPositionChangeEvents();

  // For `<list>`
  if (operation_id == 0) {
    return;
  }
  int list_id = static_cast<int32_t>(operation_id >> 32);

  auto list_iterator = ui_holder_.find(list_id);
  auto child_iterator = ui_holder_.find(component_id);
  if (list_iterator == ui_holder_.end() || child_iterator == ui_holder_.end()) {
    return;
  }
  UIBase* ui_base = list_iterator->second.get();
  if (ui_base && ui_base->IsList()) {
    UIList* list_view = static_cast<UIList*>(ui_base);
    UIBase* child = child_iterator->second.get();
    list_view->OnLayoutFinish(child, operation_id);
  }
}

void UIOwner::SetSoftInputMode(const std::string& mode) const {
  if (destroyed_ || !env_ || !js_ui_context_) {
    return;
  }
  // Values of ArkTS UIContext.KeyboardAvoidMode (API 14+), not the
  // ArkUI_KeyboardAvoidMode enum for native custom dialogs.
  constexpr int32_t kOffset = 0;
  constexpr int32_t kResize = 1;
  constexpr int32_t kNone = 4;
  // Like Android, unrecognized strings fall back to the unspecified mode.
  int32_t keyboard_mode = kOffset;
  if (mode == "nothing") {
    keyboard_mode = kNone;
  } else if (mode == "resize") {
    keyboard_mode = kResize;
  }

  base::NapiHandleScope scope(env_);
  napi_value receiver =
      base::NapiUtil::GetReferenceNapiValue(env_, js_ui_context_);
  napi_value callback;
  napi_valuetype type;
  if (!receiver ||
      napi_get_named_property(env_, receiver, "setKeyboardAvoidMode",
                              &callback) != napi_ok ||
      napi_typeof(env_, callback, &type) != napi_ok || type != napi_function) {
    LOGE("UIContext.setKeyboardAvoidMode is unavailable");
    return;
  }
  napi_value argument;
  if (napi_create_int32(env_, keyboard_mode, &argument) != napi_ok) {
    LOGE("Failed to create soft input mode argument");
    return;
  }
  napi_value result;
  if (napi_call_function(env_, receiver, callback, 1, &argument, &result) !=
      napi_ok) {
    LOGE("Failed to set Harmony soft input mode");
  }
}

void UIOwner::NotifyIntrinsicContentSizeChangedIfNeeded() {
  if (destroyed_ || !root_) {
    return;
  }

  float width = root_->width_;
  float height = root_->height_;
  if (base::FloatsEqual(width, last_intrinsic_content_width_) &&
      base::FloatsEqual(height, last_intrinsic_content_height_)) {
    return;
  }

  last_intrinsic_content_width_ = width;
  last_intrinsic_content_height_ = height;
  if (intrinsic_content_size_change_callback_) {
    intrinsic_content_size_change_callback_(width, height);
  }

  if (!env_ || !js_this_) {
    return;
  }

  base::NapiHandleScope scope(env_);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  if (!js_recv) {
    return;
  }

  napi_value callback;
  if (napi_get_named_property(env_, js_recv,
                              "notifyIntrinsicContentSizeChanged",
                              &callback) != napi_ok) {
    return;
  }
  napi_valuetype type;
  if (napi_typeof(env_, callback, &type) != napi_ok || type != napi_function) {
    return;
  }

  size_t argc = 2;
  napi_value argv[argc];
  napi_create_double(env_, width, &argv[0]);
  napi_create_double(env_, height, &argv[1]);

  napi_value result;
  napi_call_function(env_, js_recv, callback, argc, argv, &result);
}

void UIOwner::UpdateContentOffsetForListContainer(int32_t list_sign,
                                                  float content_size,
                                                  float delta_x, float delta_y,
                                                  bool is_init_scroll_offset,
                                                  bool from_layout) {
  const auto it = ui_holder_.find(list_sign);
  if (it != ui_holder_.end()) {
    UIBase* ui_list = it->second.get();
    if (ui_list && ui_list->IsList()) {
      UIList* list_view = static_cast<UIList*>(ui_list);
      list_view->UpdateContentSizeAndOffset(content_size, delta_x, delta_y,
                                            is_init_scroll_offset, from_layout);
    }
  }
}

void UIOwner::UpdateScrollInfo(int32_t list_sign, bool smooth,
                               float estimated_offset, bool scrolling) {
  const auto it = ui_holder_.find(list_sign);
  if (it != ui_holder_.end()) {
    UIBase* ui_base = it->second.get();
    if (ui_base && ui_base->IsList()) {
      UIList* list_view = static_cast<UIList*>(ui_base);
      list_view->UpdateScrollInfo(smooth, estimated_offset, scrolling);
    }
  }
}

void UIOwner::InsertListItemPaintingNode(int list_sign, int child_sign) {
  const auto list_iterator = ui_holder_.find(list_sign);
  const auto child_iterator = ui_holder_.find(child_sign);

  if (list_iterator == ui_holder_.end() || child_iterator == ui_holder_.end()) {
    return;
  }
  UIBase* ui_base = list_iterator->second.get();
  if (ui_base && ui_base->IsList()) {
    UIList* ui_list = static_cast<UIList*>(ui_base);
    UIComponent* child =
        static_cast<UIComponent*>(child_iterator->second.get());
    ui_list->InsertListItemNode(child);
  }
}

void UIOwner::RemoveListItemPaintingNode(int list_sign, int child_sign) {
  const auto list_iterator = ui_holder_.find(list_sign);
  const auto child_iterator = ui_holder_.find(child_sign);

  if (list_iterator == ui_holder_.end() || child_iterator == ui_holder_.end()) {
    return;
  }
  UIBase* ui_base = list_iterator->second.get();
  if (ui_base && ui_base->IsList()) {
    UIList* list_view = static_cast<UIList*>(ui_base);
    UIComponent* child =
        static_cast<UIComponent*>(child_iterator->second.get());
    list_view->RemoveListItemNode(child);
  }
}

void UIOwner::ListCellWillAppear(int sign, const std::string& item_key) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    UIBase* list_item = it->second.get();
    if (list_item && list_item->Parent() && list_item->Parent()->IsList()) {
      list_item->OnListCellAppear(item_key, list_item->Parent());
    }
  }
}

void UIOwner::ListCellDisappear(int sign, bool isExist,
                                const std::string& item_key) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    UIBase* list_item = it->second.get();
    if (list_item && list_item->Parent() && list_item->Parent()->IsList()) {
      list_item->OnListCellDisAppear(item_key, list_item->Parent(), isExist);
    }
  }
}

void UIOwner::ListReusePaintingNode(int sign, const std::string& item_key) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    UIBase* list_item = it->second.get();
    if (list_item && list_item->Parent() && list_item->Parent()->IsList()) {
      list_item->OnListCellPrepareForReuse(item_key, list_item->Parent());
    }
  }
}

void UIOwner::PrepareForDestroy() {
  if (destroyed_) {
    return;
  }
  draw_end_timing_frame_state_.reset();
  accessibility_exclusive_.clear();
  for (const auto& entry : ui_holder_) {
    entry.second->DestroyForegroundFilter();
  }
  if (root_) {
    root_->DestroyForegroundFilter();
  }
  ui_holder_.clear();
  layout_changed_nodes_.clear();
  invalidation_observer_count_ = 0;
  pending_invalidation_observers_.clear();
  keyboard_event_observers_.clear();
  window_state_listeners_.clear();
  external_memory_report_candidate_ids_.clear();
  external_memory_report_pending_ = false;
  position_change_listeners_.clear();
  if (position_change_dispatch_state_) {
    position_change_dispatch_state_->owner = nullptr;
    position_change_dispatch_state_->pending = false;
  }
  keyboard_avoiding_active_owner_ = kInvalidKeyboardAvoidingSign;
  keyboard_avoiding_last_event_owner_ = kInvalidKeyboardAvoidingSign;
  keyboard_height_ = 0.f;
  keyboard_avoiding_screen_bottom_ = 0.f;
  current_avoid_distance_ = 0.f;
  last_intrinsic_content_width_ = 0.f;
  last_intrinsic_content_height_ = 0.f;
  attach_lynx_page_ui_callback_ = nullptr;
  intrinsic_content_size_change_callback_ = nullptr;
  root_ui_created_ = false;
  root_ = nullptr;
  destroyed_ = true;
}

UIOwner::~UIOwner() {
  draw_end_timing_frame_state_.reset();
  if (position_change_dispatch_state_) {
    position_change_dispatch_state_->owner = nullptr;
    position_change_dispatch_state_->pending = false;
  }
  if (gesture_arena_manager_ &&
      gesture_arena_manager_->UsesUnifiedGestureHandler()) {
    gesture_arena_manager_->OnDestroy();
  }
}

void UIOwner::AttachPageRoot(NativeNodeContent* content) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_ATTACH_PAGE_ROOT);
  Root()->AttachToNodeContent(content);
}

void UIOwner::SetAttachLynxPageUICallback(AttachLynxPageUICallback callback) {
  attach_lynx_page_ui_callback_ = std::move(callback);
  if (attach_lynx_page_ui_callback_ && root_ui_created_ && root_) {
    attach_lynx_page_ui_callback_(root_.get());
  }
}

void UIOwner::SetIntrinsicContentSizeChangeCallback(
    IntrinsicContentSizeChangeCallback callback) {
  intrinsic_content_size_change_callback_ = std::move(callback);
}

void UIOwner::UpdateExtraData(
    int sign, const fml::RefPtr<fml::RefCountedThreadSafeStorage>& extra_data) {
  if (auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    it->second->UpdateExtraData(extra_data);
  }
}

void UIOwner::SetFrameAppBundle(
    int sign, std::shared_ptr<tasm::LynxTemplateBundle> bundle) {
  if (!bundle) {
    return;
  }
  if (auto it = ui_holder_.find(sign);
      it != ui_holder_.end() && it->second->Tag() == UIFrame::kTag) {
    static_cast<UIFrame*>(it->second.get())
        ->SetFrameAppBundle(std::move(bundle));
  }
}

int32_t UIOwner::GetTagInfo(const std::string& tag) const {
  int node_type;

  auto* node_info = context_->GetNodeInfo(tag);
  if (node_info) {
    node_type = node_info->node_type;
  } else {
    auto ret = GetJSNodeType(0, tag);
    node_type = ret != 0 ? ret : LayoutNodeType::COMMON;
  }
  return node_type;
}

void UIOwner::SetGestureDetectorState(int64_t id, int32_t gesture_id,
                                      int32_t state) const {
  const auto it = ui_holder_.find(id);
  if (it != ui_holder_.end()) {
    UIBase* ui_base = it->second.get();
    ui_base->SetGestureDetectorState(gesture_id, state);
  }
}

UIBase* UIOwner::FindUIBySign(int sign) const {
  if (const auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    return it->second.get();
  }
  return nullptr;
}

void UIOwner::SaveKeyboardAvoidingTarget(UIBase* owner, bool avoid_keyboard,
                                         float spacing) {
  if (!owner) {
    return;
  }
  keyboard_avoiding_active_owner_ = owner->Sign();
  keyboard_avoiding_last_event_owner_ = owner->Sign();
  avoid_keyboard_ = avoid_keyboard;
  avoid_keyboard_spacing_ = spacing;
}

void UIOwner::KeyboardAvoidingInputDidFocus(UIBase* owner, bool avoid_keyboard,
                                            float spacing) {
  if (owner && owner->Sign() == keyboard_avoiding_active_owner_ &&
      avoid_keyboard == avoid_keyboard_ &&
      std::fabs(spacing - avoid_keyboard_spacing_) < 0.5f) {
    return;
  }
  SaveKeyboardAvoidingTarget(owner, avoid_keyboard, spacing);
  UpdateKeyboardAvoidDistance();
}

void UIOwner::KeyboardAvoidingInputDidBlur(UIBase* owner,
                                           bool is_focus_transition) {
  if (!owner) {
    return;
  }
  if (owner->Sign() == keyboard_avoiding_active_owner_) {
    keyboard_avoiding_last_event_owner_ = owner->Sign();
    if (!is_focus_transition && keyboard_height_ <= 0.f) {
      keyboard_avoiding_active_owner_ = kInvalidKeyboardAvoidingSign;
      ApplyKeyboardAvoidDistance(0.f);
    }
  }
}

void UIOwner::KeyboardAvoidingInputDidLayout(UIBase* owner, bool avoid_keyboard,
                                             float spacing) {
  if (!owner || owner->Sign() != keyboard_avoiding_active_owner_) {
    return;
  }
  SaveKeyboardAvoidingTarget(owner, avoid_keyboard, spacing);
  UpdateKeyboardAvoidDistance();
}

void UIOwner::AvoidKeyboardPropsDidChangeForOwner(UIBase* owner,
                                                  bool avoid_keyboard,
                                                  float spacing) {
  if (!owner || owner->Sign() != keyboard_avoiding_active_owner_) {
    return;
  }
  SaveKeyboardAvoidingTarget(owner, avoid_keyboard, spacing);
  UpdateKeyboardAvoidDistance();
}

void UIOwner::KeyboardWillShowForOwner(UIBase* owner, float keyboard_height,
                                       bool avoid_keyboard, float spacing) {
  if (!owner) {
    return;
  }
  keyboard_height_ = keyboard_height;
  SaveKeyboardAvoidingTarget(owner, avoid_keyboard, spacing);
  UpdateKeyboardAvoidDistance();
}

bool UIOwner::KeyboardWillHideForOwner(UIBase* owner) {
  if (!owner) {
    return false;
  }
  int32_t sign = owner->Sign();
  if (sign != keyboard_avoiding_active_owner_ &&
      sign != keyboard_avoiding_last_event_owner_) {
    return false;
  }
  keyboard_height_ = 0.f;
  keyboard_avoiding_active_owner_ = kInvalidKeyboardAvoidingSign;
  keyboard_avoiding_last_event_owner_ = kInvalidKeyboardAvoidingSign;
  ApplyKeyboardAvoidDistance(0.f);
  return true;
}

void UIOwner::UpdateKeyboardAvoidDistance() {
  UIBase* active_owner = FindUIBySign(keyboard_avoiding_active_owner_);
  if (!active_owner) {
    keyboard_avoiding_active_owner_ = kInvalidKeyboardAvoidingSign;
    ApplyKeyboardAvoidDistance(0.f);
    return;
  }
  ApplyKeyboardAvoidDistance(CalculateKeyboardAvoidDistance(active_owner));
}

void UIOwner::ApplyKeyboardAvoidDistance(float target_distance) {
  float distance = std::max(0.f, target_distance);
  if (std::fabs(distance - current_avoid_distance_) < 0.5f) {
    if (distance == 0.f && current_avoid_distance_ != 0.f) {
      current_avoid_distance_ = distance;
      OnAvoidKeyboardCallback(0.f);
      return;
    }
    current_avoid_distance_ = distance;
    return;
  }
  current_avoid_distance_ = distance;
  OnAvoidKeyboardCallback(-current_avoid_distance_);
}

float UIOwner::CalculateKeyboardAvoidDistance(UIBase* owner) {
  if (!owner || !avoid_keyboard_ || !context_) {
    return 0.f;
  }
  float screen_bottom = GetKeyboardAvoidingScreenBottom();
  if (keyboard_height_ <= 0.f) {
    return 0.f;
  }
  float rect[4] = {0.f, 0.f, owner->width_, owner->height_};
  LynxUIHelper::ConvertRectFromUIToScreen(rect, owner, rect);
  float input_bottom_before_avoid = rect[3] + current_avoid_distance_;
  float bottom_to_screen = screen_bottom - input_bottom_before_avoid;
  return std::max(
      0.f, keyboard_height_ - bottom_to_screen + avoid_keyboard_spacing_);
}

float UIOwner::GetKeyboardAvoidingScreenBottom() {
  if (!context_) {
    return 0.f;
  }
  float screen_bottom = 0.f;
  UIRoot* root = context_->Root();
  if (root && root->height_ > 0.f) {
    ArkUI_IntOffset root_offset;
    OH_ArkUI_NodeUtils_GetLayoutPositionInScreen(root->GetProxyNode(),
                                                 &root_offset);
    screen_bottom =
        root_offset.y / root->GetContext()->ScaledDensity() + root->height_;
  }
  if (screen_bottom <= 0.f) {
    float screen_size[2] = {0.f, 0.f};
    context_->ScreenSize(screen_size);
    screen_bottom = screen_size[1];
  }
  if (screen_bottom <= 0.f) {
    return keyboard_avoiding_screen_bottom_;
  }
  if (keyboard_height_ <= 0.f) {
    keyboard_avoiding_screen_bottom_ = screen_bottom;
  } else if (keyboard_avoiding_screen_bottom_ <= 0.f ||
             screen_bottom > keyboard_avoiding_screen_bottom_) {
    keyboard_avoiding_screen_bottom_ = screen_bottom;
  }
  return keyboard_avoiding_screen_bottom_ > 0.f
             ? keyboard_avoiding_screen_bottom_
             : screen_bottom;
}

void UIOwner::ResetKeyboardAvoidingTargetIfNeeded(int32_t sign) {
  if (sign != keyboard_avoiding_active_owner_ &&
      sign != keyboard_avoiding_last_event_owner_) {
    return;
  }
  keyboard_avoiding_active_owner_ = kInvalidKeyboardAvoidingSign;
  keyboard_avoiding_last_event_owner_ = kInvalidKeyboardAvoidingSign;
  keyboard_height_ = 0.f;
  ApplyKeyboardAvoidDistance(0.f);
}

UIBase* UIOwner::FindUIByIdSelector(const std::string& id_selector) const {
  if (id_selector.empty()) {
    return nullptr;
  }
  for (const auto it : ui_holder_) {
    if (it.second->IdSelector() == id_selector) {
      return it.second.get();
    }
  }
  return nullptr;
}

UIOwner::UIOwner() {
  id_ = "lynx-" + std::to_string(reinterpret_cast<uintptr_t>(this)) + "-";
  position_change_dispatch_state_ =
      std::make_shared<PositionChangeDispatchState>(this);
}

napi_value UIOwner::Constructor(napi_env env, napi_callback_info info) {
  napi_value js_object;
  UIOwner* owner = new UIOwner();
  /**
   * 0 - js object ref
   * 1 - create function ref
   * 2 - uiContext ref
   * 3 - create NodeContent ref
   * 4 - startFluencyTrace function ref
   * 5 - stopFluencyTrace function ref
   * 6 - getTagInfo ref
   * 7 - postDrawEndTimingFrameCallback function ref
   * 8 - onAvoidKeyboardCallback function ref
   * 9 - OnResourceLoadCallback function ref
   * 10 - createFrameHost function ref
   */
  size_t argc = 11;
  napi_value argv[11] = {nullptr};
  owner->env_ = env;
  napi_get_cb_info(env, info, &argc, argv, &js_object, nullptr);
  napi_create_reference(env, argv[0], 0, &owner->js_this_);
  napi_create_reference(env, argv[1], 0, &owner->js_create_);
  OH_ArkUI_GetContextFromNapiValue(env, argv[2], &owner->ark_ui_context_);
  napi_create_reference(env, argv[2], 1, &owner->js_ui_context_);
  napi_create_reference(env, argv[3], 0, &owner->js_create_node_content_);
  napi_create_reference(env, argv[4], 0, &owner->js_start_fluency_trace_);
  napi_create_reference(env, argv[5], 0, &owner->js_stop_fluency_trace_);
  napi_create_reference(env, argv[6], 0, &owner->js_get_node_type_);
  napi_create_reference(env, argv[7], 0,
                        &owner->post_draw_end_timing_frame_callback_);
  napi_create_reference(env, argv[8], 0, &owner->on_avoid_keyboard_callback_);
  napi_create_reference(env, argv[9], 0, &owner->on_resource_load_callback_);
  if (argc > 10 && argv[10]) {
    napi_valuetype create_frame_host_type;
    napi_typeof(env, argv[10], &create_frame_host_type);
    if (create_frame_host_type == napi_function) {
      napi_create_reference(env, argv[10], 1, &owner->js_create_frame_host_);
    }
  }
  napi_wrap(
      env, js_object, owner,
      [](napi_env env, void* data, void* hint) -> void {}, nullptr, nullptr);
  return js_object;
}

napi_value UIOwner::AttachPageRoot(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[argc];
  napi_value js_this;
  napi_get_cb_info(env, info, &argc, argv, &js_this, nullptr);
  UIOwner* owner = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  if (!owner) {
    return nullptr;
  }
  NativeNodeContent* native_node_content;
  napi_unwrap(env, argv[0], reinterpret_cast<void**>(&native_node_content));
  owner->AttachPageRoot(native_node_content);
  return nullptr;
}

napi_value UIOwner::GetId(napi_env env, napi_callback_info info) {
  UIOwner* owner = nullptr;
  napi_value js_this = nullptr;
  size_t argc = 0;
  napi_get_cb_info(env, info, &argc, nullptr, &js_this, nullptr);
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  if (!owner) {
    return nullptr;
  }
  napi_value id;
  napi_create_string_latin1(env, owner->Id().data(), owner->Id().length(), &id);
  return id;
}

napi_value UIOwner::Destroy(napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value argv[argc];
  napi_get_cb_info(env, info, &argc, argv, &js_this, nullptr);

  UIOwner* obj = nullptr;
  napi_status status =
      napi_remove_wrap(env, js_this, reinterpret_cast<void**>(&obj));
  NAPI_THROW_IF_FAILED_NULL(env, status, "UIOwner napi_remove_wrap failed!");
  // Invalidate the root before releasing its native owner. Runtime destruction
  // owns the Page's final cleanup.
  if (auto input_context = obj->context_->GetNativePaintingContext();
      input_context && obj->root_) {
    input_context->NotifyInputRootStateChanged(obj->root_->Sign(), false,
                                               false);
  }
  if (obj->gesture_arena_manager_ &&
      obj->gesture_arena_manager_->UsesUnifiedGestureHandler()) {
    obj->gesture_arena_manager_->OnDestroy();
  }
  obj->context_->ResetUIOwner();
  obj->PrepareForDestroy();
  napi_delete_reference(env, obj->js_create_);
  napi_delete_reference(env, obj->js_create_node_content_);
  napi_delete_reference(env, obj->js_get_node_type_);
  napi_delete_reference(env, obj->post_draw_end_timing_frame_callback_);
  napi_delete_reference(env, obj->on_avoid_keyboard_callback_);
  napi_delete_reference(env, obj->on_resource_load_callback_);
  if (obj->js_create_frame_host_) {
    napi_delete_reference(env, obj->js_create_frame_host_);
  }
  napi_delete_reference(env, obj->js_this_);
  napi_delete_reference(env, obj->js_ui_context_);
  obj->js_create_ = nullptr;
  obj->js_create_node_content_ = nullptr;
  obj->js_get_node_type_ = nullptr;
  obj->post_draw_end_timing_frame_callback_ = nullptr;
  obj->on_avoid_keyboard_callback_ = nullptr;
  obj->on_resource_load_callback_ = nullptr;
  obj->js_create_frame_host_ = nullptr;
  obj->js_this_ = nullptr;
  obj->js_ui_context_ = nullptr;
  obj->env_ = nullptr;
  return nullptr;
}

napi_value UIOwner::CanConsumeTouchEvent(napi_env env,
                                         napi_callback_info info) {
  UIOwner* owner = nullptr;
  napi_value js_this = nullptr;
  size_t argc = 2;
  napi_value argv[argc];
  napi_get_cb_info(env, info, &argc, argv, &js_this, nullptr);
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  if (!owner) {
    return nullptr;
  }

  float point[2] = {0.f};
  double temp_value = 0.0;
  napi_get_value_double(env, argv[0], &temp_value);
  point[0] = static_cast<float>(temp_value);
  napi_get_value_double(env, argv[1], &temp_value);
  point[1] = static_cast<float>(temp_value);

  napi_value consumed_touch_event;
  napi_get_boolean(env, owner->CanConsumeTouchEvent(point),
                   &consumed_touch_event);
  return consumed_touch_event;
}

napi_value UIOwner::CanConsumeTouchEventAtRoot(napi_env env,
                                               napi_callback_info info) {
  UIOwner* owner = nullptr;
  napi_value js_this = nullptr;
  size_t argc = 3;
  napi_value argv[argc];
  napi_get_cb_info(env, info, &argc, argv, &js_this, nullptr);
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  if (!owner) {
    return nullptr;
  }

  float point[2] = {0.f};
  double temp_value = 0.0;
  napi_get_value_double(env, argv[0], &temp_value);
  point[0] = static_cast<float>(temp_value);
  napi_get_value_double(env, argv[1], &temp_value);
  point[1] = static_cast<float>(temp_value);

  NativeNodeContent* content{nullptr};
  napi_unwrap(env, argv[2], reinterpret_cast<void**>(&content));

  napi_value consumed_touch_event;
  napi_get_boolean(env,
                   owner->CanConsumeTouchEventAtRoot(
                       point, content ? content->UI() : nullptr),
                   &consumed_touch_event);
  return consumed_touch_event;
}

napi_value UIOwner::UpdateRootTarget(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[argc];
  napi_value js_this;
  napi_get_cb_info(env, info, &argc, argv, &js_this, nullptr);
  UIOwner* owner = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  if (!owner) {
    return nullptr;
  }
  NativeNodeContent* content{nullptr};
  napi_unwrap(env, argv[0], reinterpret_cast<void**>(&content));

  auto* node = content;
  if (node && node->UI()) {
    owner->UpdateRootTarget(node->UI());
  }
  return nullptr;
}

napi_value UIOwner::OnEnterForeground(napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_get_cb_info(env, info, &argc, nullptr, &js_this, nullptr);

  UIOwner* obj = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!obj) {
    return nullptr;
  }
  obj->OnEnterForeground();
  return nullptr;
}

napi_value UIOwner::OnEnterBackground(napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_get_cb_info(env, info, &argc, nullptr, &js_this, nullptr);

  UIOwner* obj = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!obj) {
    return nullptr;
  }
  obj->OnEnterBackground();
  return nullptr;
}

napi_value UIOwner::OnWindowFocusChanged(napi_env env,
                                         napi_callback_info info) {
  napi_value js_this;
  napi_value argument;
  size_t argc = 1;
  napi_get_cb_info(env, info, &argc, &argument, &js_this, nullptr);
  UIOwner* owner = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  bool focused = false;
  if (owner && argc == 1 &&
      napi_get_value_bool(env, argument, &focused) == napi_ok) {
    owner->OnWindowFocusChanged(focused);
  }
  return nullptr;
}

napi_value UIOwner::SetLynxImageConfig(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[argc];
  napi_value js_this;
  napi_get_cb_info(env, info, &argc, argv, &js_this, nullptr);

  UIOwner* owner = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&owner));
  if (!owner) {
    return nullptr;
  }

  lepus_value image_config =
      base::NapiConvertHelper::JSONToLepusValue(env, argv[0]);
  if (image_config.IsObject()) {
    bool enable_callback = false;
    bool enable_redirect_url = false;
    lepus_value enable_value =
        image_config.GetProperty("enableImageLoadCallback");
    if (enable_value.IsBool()) {
      enable_callback = enable_value.Bool();
    }
    enable_value = image_config.GetProperty("enableRedirectUrl");
    if (enable_value.IsBool()) {
      enable_redirect_url = enable_value.Bool();
    }
    owner->InitLynxImageConfig(enable_callback, enable_redirect_url);
  }

  return nullptr;
}

bool UIOwner::CanConsumeTouchEvent(float point[2]) {
  return event_dispatcher_->CanConsumeTouchEvent(point);
}

bool UIOwner::CanConsumeTouchEventAtRoot(float point[2], UIBase* root) {
  return event_dispatcher_->CanConsumeTouchEventAtRoot(point, root);
}

void UIOwner::UpdateRootTarget(UIBase* root) {
  event_dispatcher_->UpdateRootTarget(root);
}

void UIOwner::OnEnterForeground() {
  for (const auto& it : window_state_listeners_) {
    it->OnEnterForeground();
  }
}

void UIOwner::OnEnterBackground() {
  for (const auto& it : window_state_listeners_) {
    it->OnEnterBackground();
  }
}

void UIOwner::OnWindowFocusChanged(bool focused) {
  event_dispatcher_->SetInputWindowFocused(focused);
  if (auto input_context = context_->GetNativePaintingContext();
      input_context && input_context->IsRawInputEnabled() && root_) {
    auto* root = static_cast<UIRoot*>(root_.get());
    const bool root_focused =
        focused && NodeManager::Instance().GetAttribute<int32_t>(
                       root->GetProxyNode(), NODE_FOCUS_STATUS) != 0;
    input_context->NotifyInputRootStateChanged(
        root->Sign(), root->IsAttachedToViewTree(), root_focused);
  }
}

void UIOwner::InvokeUIMethod(int32_t id, const std::string& method,
                             PropBundleHarmony* args, int32_t callback_id) {
  base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback =
      [context = std::weak_ptr(context_), callback_id](
          int32_t code, const lepus::Value& data) {
        auto ctx = context.lock();
        if (!ctx) {
          return;
        }
        auto ret = lepus::Dictionary::Create();
        ret->SetValue("code", code);
        ret->SetValue("data", data);
        ctx->CallJSApiCallbackWithValue(callback_id, lepus::Value(ret));
      };
  const auto it = ui_holder_.find(id);
  if (it == ui_holder_.end()) {
    callback(LynxGetUIResult::NODE_NOT_FOUND,
             lepus::Value("ui not found for id: " + std::to_string(id)));
    return;
  }

  auto map = lepus::Dictionary::Create();
  for (const auto& p : args->GetProps()) {
    map->SetValue(p.first, p.second);
  }
  it->second->InvokeMethod(method, lepus::Value(map), std::move(callback));
}

UIBase* UIOwner::FindLynxUIByComponentId(const std::string& component_id) {
  if (component_id.empty() || component_id == kDefaultComponentId) {
    return root_.get();
  }
  int32_t sign = kLynxRootSign;
  if (const auto& it = component_map_.find(component_id);
      it != component_map_.end()) {
    sign = it->second;
  }

  if (sign == kLynxRootSign) {
    return root_.get();
  }
  return FindUIBySign(sign);
}

void UIOwner::InvokeUIMethod(
    const std::string& component_id, const std::string& node,
    const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  bool by_ref_id = false;
  if (args.IsTable()) {
    const auto& param = args.Table();
    by_ref_id = param->size() != 0 && param->GetValue("_isCallByRefId").Bool();
  }
  auto component = FindLynxUIByComponentId(component_id);
  UIBase* ui = nullptr;
  if (component) {
    ui = component->FindViewById(node, by_ref_id);
  }
  if (!ui) {
    callback(LynxGetUIResult::NODE_NOT_FOUND,
             lepus::Value("ui not found for: " + node));
  } else {
    ui->InvokeMethod(method, args, std::move(callback));
  }
}

void UIOwner::InvokeUIMethod(
    int32_t id, const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  const auto it = ui_holder_.find(id);
  if (it == ui_holder_.end()) {
    callback(LynxGetUIResult::NODE_NOT_FOUND,
             lepus::Value("ui not found for id: " + std::to_string(id)));
    return;
  }
  if (args.IsJSValue()) {
    it->second->InvokeMethod(method, args.ToLepusValue(), std::move(callback));
  } else {
    it->second->InvokeMethod(method, args, std::move(callback));
  }
}

void UIOwner::SetKeyframes(PropBundleHarmony* prop_bundle) {
  const auto& props = prop_bundle->GetProps();
  if (auto it = props.find("keyframes"); it != props.end()) {
    context_->SetKeyframes(it->second);
  }
}

void UIOwner::AddUIToExposedMap(UIBase* ui, std::string unique_id,
                                lepus::Value extra_data, bool is_custom_event) {
  ui_observer_->AddUIToExposedMap(ui, std::move(unique_id),
                                  std::move(extra_data), is_custom_event);
}

void UIOwner::RemoveUIFromExposedMap(UIBase* ui, std::string unique_id) {
  ui_observer_->RemoveUIFromExposedMap(ui, std::move(unique_id));
}

void UIOwner::RefreshUIInExposedMap(UIBase* ui, std::string unique_id) {
  ui_observer_->RefreshUIInExposedMap(ui, std::move(unique_id));
}

void UIOwner::TriggerExposureCheck() { ui_observer_->TriggerExposureCheck(); }

void UIOwner::StopExposure(const lepus::Value& options) {
  ui_observer_->StopExposure(options);
}

void UIOwner::ResumeExposure() { ui_observer_->ResumeExposure(); }

void UIOwner::OnRootAttachedToViewTree() {
  ui_observer_->OnRootAttachedToViewTree();
  RequestPositionChangeEvents();
}

void UIOwner::OnRootDetachedFromViewTree() {
  ui_observer_->OnRootDetachedFromViewTree();
}

void UIOwner::SetObserverFrameRate(const lepus::Value& options) {
  ui_observer_->SetObserverFrameRate(options);
}

void UIOwner::CreateUIIntersectionObserver(int intersection_observer_id,
                                           const std::string& js_component_id,
                                           const lepus::Value& options) {
  ui_observer_->CreateUIIntersectionObserver(intersection_observer_id,
                                             js_component_id, options);
}

UIIntersectionObserver* UIOwner::GetUIIntersectionObserver(
    int intersection_observer_id) {
  return ui_observer_->GetUIIntersectionObserver(intersection_observer_id);
}

void UIOwner::NotifyUIScroll() {
  ui_observer_->NotifyUIScroll();
  RequestPositionChangeEvents();
}

void UIOwner::UpdatePositionChangeListener(int32_t sign, bool listens) {
  if (listens) {
    const bool was_empty = position_change_listeners_.empty();
    if (position_change_listeners_.insert(sign).second) {
      if (was_empty && root_) {
        reinterpret_cast<UIRoot*>(root_.get())
            ->SetPositionChangeObservationEnabled(true);
      }
    }
    RequestPositionChangeEvents();
    return;
  }

  position_change_listeners_.erase(sign);
  if (position_change_listeners_.empty() && root_) {
    reinterpret_cast<UIRoot*>(root_.get())
        ->SetPositionChangeObservationEnabled(false);
  }
}

void UIOwner::RequestPositionChangeEvents() {
  if (destroyed_ || position_change_listeners_.empty() ||
      position_change_dispatch_state_->pending || !GetUITaskRunner()) {
    return;
  }
  position_change_dispatch_state_->pending = true;
  std::weak_ptr<PositionChangeDispatchState> weak_state =
      position_change_dispatch_state_;
  PostTaskOnUIThread([weak_state]() {
    auto state = weak_state.lock();
    if (!state || state->owner == nullptr || !state->pending) {
      return;
    }
    state->owner->DispatchPositionChangeEventsNow();
  });
}

void UIOwner::DispatchPositionChangeEventsNow() {
  position_change_dispatch_state_->pending = false;
  if (position_change_listeners_.empty()) {
    return;
  }
  UIRoot* root = root_ ? reinterpret_cast<UIRoot*>(root_.get()) : nullptr;
  if (destroyed_ || root == nullptr || !root->IsAttachedToViewTree() ||
      context_ == nullptr) {
    return;
  }

  std::vector<int32_t> listeners(position_change_listeners_.begin(),
                                 position_change_listeners_.end());
  for (int32_t sign : listeners) {
    auto it = ui_holder_.find(sign);
    if (it == ui_holder_.end()) {
      position_change_listeners_.erase(sign);
      continue;
    }
    UIBase* ui = it->second.get();
    if (!ui->HasResponseChainEvent("positionchange")) {
      position_change_listeners_.erase(sign);
      continue;
    }
    if (IsAttachedToRoot(ui)) {
      ui->SendPositionChangeEvent();
    }
  }
  if (position_change_listeners_.empty()) {
    root->SetPositionChangeObservationEnabled(false);
  }
}

bool UIOwner::IsAttachedToRoot(UIBase* ui) const {
  UIBase* current = ui;
  while (current != nullptr && current != root_.get()) {
    current = current->Parent();
  }
  return current == root_.get();
}

void UIOwner::OnTouchEvent(const ArkUI_UIInputEvent* event, UIBase* root,
                           bool from_overlay) {
  event_dispatcher_->OnTouchEvent(event, root, from_overlay);
}

void UIOwner::EmulateTouch(const std::string& event_type, int x, int y,
                           const std::string& button, float delta_x,
                           float delta_y, int modifiers, int click_count) {
  event_dispatcher_->EmulateTouch(event_type, x, y, button, delta_x, delta_y,
                                  modifiers, click_count);
}

bool UIOwner::EventThrough() { return event_dispatcher_->EventThrough(); }

bool UIOwner::ShouldBlockNativeEvent() {
  return event_dispatcher_->ShouldBlockNativeEvent();
}

void UIOwner::SetFocusedTarget(
    const std::weak_ptr<EventTarget>& focused_target) {
  event_dispatcher_->SetFocusedTarget(focused_target);
}

void UIOwner::UnsetFocusedTarget(
    const std::weak_ptr<EventTarget>& focused_target) {
  event_dispatcher_->UnsetFocusedTarget(focused_target);
}

void UIOwner::AttachGesturesToRoot(UIBase* root) {
  event_dispatcher_->AttachGesturesToRoot(root);
}

void UIOwner::AttachGesturesToOverlayRoot(UIBase* root, int32_t level) {
  event_dispatcher_->AttachGesturesToOverlayRoot(root, level);
}

void UIOwner::DetachGesturesFromRoot(UIBase* root) {
  event_dispatcher_->DetachGesturesFromRoot(root);
}

void UIOwner::OnGestureRecognized(UIBase* ui) {
  event_dispatcher_->OnGestureRecognized(ui);
}

void UIOwner::OnGestureRecognizedWithSign(int sign) {
  event_dispatcher_->OnGestureRecognizedWithSign(sign);
}

void UIOwner::UpdateNativeInteractionEnabledForTree(UIBase* root) {
  event_dispatcher_->UpdateNativeInteractionEnabledForTree(root);
}

void UIOwner::SetEnableMultiTouch(bool enable_multi_touch) {
  event_dispatcher_->SetEnableMultiTouch(enable_multi_touch);
}

void UIOwner::SetTapSlop(const std::string& tap_slop) {
  event_dispatcher_->SetTapSlop(tap_slop);
}

void UIOwner::SetHasTouchPseudo(bool has_touch_pseudo) {
  event_dispatcher_->SetHasTouchPseudo(has_touch_pseudo);
}

void UIOwner::SetEnableFiberTargetOnlyDestroy(bool enable) {
  enable_fiber_target_only_destroy_ = enable;
}

void UIOwner::SetLongPressDuration(int32_t long_press_duration) {
  event_dispatcher_->SetLongPressDuration(long_press_duration);
}

void UIOwner::SetRawInputEnabled(bool enabled) {
  if (!js_this_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value receiver = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value callback;
  if (!receiver || napi_get_named_property(env_, receiver, "setRawInputEnabled",
                                           &callback) != napi_ok) {
    return;
  }
  napi_value argument;
  napi_get_boolean(env_, enabled, &argument);
  napi_value result;
  if (napi_call_function(env_, receiver, callback, 1, &argument, &result) !=
      napi_ok) {
    LOGE("Failed to configure raw input event ownership");
  }
}

void UIOwner::SendEvent(const LynxEvent& event) const {
  event_emitter_->SendEvent(event);
}

bool UIOwner::StartEventGenerate(const TouchEvent& touch_event) const {
  if (!context_) {
    return false;
  }
  return context_->StartEventGenerate(touch_event);
}

void UIOwner::SetEventID(int64_t event_id) {
  event_emitter_->SetEventID(event_id);
}

void UIOwner::StartEventCapture(int64_t event_id) const {
  if (!context_) {
    return;
  }
  context_->StartEventCapture(event_id);
}

void UIOwner::StartEventBubble(int64_t event_id) const {
  if (!context_) {
    return;
  }
  context_->StartEventBubble(event_id);
}

void UIOwner::StartEventFire(bool is_stop, int64_t event_id) const {
  if (!context_) {
    return;
  }
  context_->StartEventFire(is_stop, event_id);
}

void UIOwner::HandleTouchEvent(const TouchEvent& touch_event) const {
  context_->HandleTouchEvent(touch_event);
}

void UIOwner::HandleMultiTouchEvent(const TouchEvent& touch_event) const {
  context_->HandleMultiTouchEvent(touch_event);
}

void UIOwner::HandleCustomEvent(const CustomEvent& custom_event) const {
  context_->HandleCustomEvent(custom_event);
}

void UIOwner::SendPseudoStatusEvents(
    std::vector<event::PseudoStatusChange> changes) const {
  event_emitter_->SendPseudoStatusEvents(std::move(changes));
}

void UIOwner::OnPseudoStatusesChanged(
    std::vector<event::PseudoStatusChange> changes) const {
  context_->OnPseudoStatusesChanged(std::move(changes));
}

void UIOwner::ConsumeGesture(int64_t id, int32_t gesture_id,
                             const lepus::Value& param) const {
  const auto it = ui_holder_.find(id);
  if (it != ui_holder_.end()) {
    UIBase* ui_base = it->second.get();
    ui_base->ConsumeGesture(gesture_id, param);
  }
}

void UIOwner::SendGlobalEvent(lepus::Value params) const {
  context_->SendGlobalEvent(std::move(params));
}

std::shared_ptr<GestureArenaManager> UIOwner::GetGestureArenaManager() const {
  return gesture_arena_manager_;
}

void UIOwner::DispatchTouchEventToGestureArena(
    const std::string& type, const std::shared_ptr<TouchEvent>& touch_event,
    const ArkUI_UIInputEvent* event) const {
  if (gesture_arena_manager_) {
    gesture_arena_manager_->DispatchTouchEventToArena(event, touch_event);
  }
}

void UIOwner::SetActiveUIToGestureArenaAtDownEvent(
    std::weak_ptr<EventTarget> target) {
  if (gesture_arena_manager_) {
    gesture_arena_manager_->SetActiveUIToArenaAtDownEvent(target);
  }
}

void UIOwner::SetVelocityToGestureArena(float velocity_x, float velocity_y) {
  if (gesture_arena_manager_) {
    gesture_arena_manager_->SetVelocity(velocity_x, velocity_y);
  }
}

void UIOwner::InitGestureArenaManager(LynxContext* context, bool unified,
                                      bool enabled) {
  // Cancel outstanding unified input even when the next page uses legacy.
  if (gesture_arena_manager_ &&
      gesture_arena_manager_->UsesUnifiedGestureHandler()) {
    auto previous = std::move(gesture_arena_manager_);
    previous->OnDestroy();
  }
  if (!enabled) return;
  gesture_arena_manager_ = std::make_shared<GestureArenaManager>(
      true, context,
      unified && LynxEnv::GetInstance().EnableUnifiedGestureHandler());
}

void UIOwner::SetEnableSyncXElementRegistry() {
  if (context_) {
    std::unordered_map<std::string, std::string> tag_map = {
        {"x-viewpager-ng", "viewpager"},
        {"x-viewpager-item-ng", "viewpager-item"},
        {"x-overlay-ng", "overlay"},
        {"x-refresh-view", "refresh"},
        {"x-refresh-header", "refresh-header"},
        {"x-blur-view", "blur-view"},
        {"x-foldview-ng", "scroll-coordinator"},
        {"x-foldview-header-ng", "scroll-coordinator-header"},
        {"x-foldview-slot-ng", "scroll-coordinator-slot"},
        {"x-foldview-slot-drag-ng", "scroll-coordinator-slot-drag"},
        {"x-foldview-toolbar-ng", "scroll-coordinator-toolbar"},
        {"x-input-ng", "input"},
        {"x-textarea-ng", "textarea"},
    };
    for (const auto& [legacy_tag_name, tag_name] : tag_map) {
      if (const auto* node_info = context_->GetNodeInfo(legacy_tag_name)) {
        context_->RegisterNodeInfo(tag_name, *node_info);
      }
    }
  }

  if (!js_this_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  if (!js_recv) {
    return;
  }

  napi_value sync_xelement_registry;
  if (napi_get_named_property(env_, js_recv, "setEnableSyncXElementRegistry",
                              &sync_xelement_registry) != napi_ok) {
    return;
  }
  napi_valuetype type;
  if (napi_typeof(env_, sync_xelement_registry, &type) != napi_ok ||
      type != napi_function) {
    return;
  }

  napi_value result;
  napi_call_function(env_, js_recv, sync_xelement_registry, 0, nullptr,
                     &result);
}

void UIOwner::GetWindowScale(float scale[2]) const {
  scale[0] = scale[1] = 1.f;
  if (!js_this_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value receiver = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value callback;
  napi_valuetype type;
  if (!receiver ||
      napi_get_named_property(env_, receiver, "getWindowScale", &callback) !=
          napi_ok ||
      napi_typeof(env_, callback, &type) != napi_ok || type != napi_function) {
    return;
  }
  napi_value result;
  if (napi_call_function(env_, receiver, callback, 0, nullptr, &result) !=
      napi_ok) {
    return;
  }
  double values[2];
  for (uint32_t i = 0; i < 2; ++i) {
    napi_value value;
    if (napi_get_element(env_, result, i, &value) != napi_ok ||
        napi_get_value_double(env_, value, &values[i]) != napi_ok ||
        !std::isfinite(values[i]) || values[i] <= 0) {
      return;
    }
  }
  scale[0] = values[0];
  scale[1] = values[1];
}

void UIOwner::PostTaskOnUIThread(base::closure task) const {
  context_->PostTaskOnUIThread(std::move(task));
}

void UIOwner::RunTaskOnUIThread(base::closure task) const {
  context_->RunOnUIThread(std::move(task));
}

void UIOwner::RunTaskOnTASMThread(base::closure task) const {
  context_->RunOnTASMThread(std::move(task));
}

const fml::RefPtr<fml::TaskRunner>& UIOwner::GetUITaskRunner() const {
  return context_->GetUITaskRunner();
}

void UIOwner::RequestExternalMemoryReport(int64_t delay_ms) {
  if (destroyed_ || context_ == nullptr || external_memory_report_pending_) {
    return;
  }
  const auto& task_runner = GetUITaskRunner();
  if (task_runner == nullptr) {
    return;
  }

  external_memory_report_pending_ = true;
  std::weak_ptr<LynxContext> weak_context = context_;
  task_runner->PostDelayedTask(
      [weak_context]() {
        auto context = weak_context.lock();
        auto* owner = context != nullptr ? context->GetUIOwner() : nullptr;
        if (owner == nullptr || owner->Destroyed()) {
          return;
        }
        owner->external_memory_report_pending_ = false;
        auto snapshot = owner->GetExternalMemorySnapshot();
        auto engine_proxy = context->GetEngineProxy();
        if (engine_proxy != nullptr) {
          engine_proxy->ReportExternalMemory(snapshot);
        }
      },
      fml::TimeDelta::FromMilliseconds(delay_ms));
}

const std::shared_ptr<base::VSyncMonitor>& UIOwner::VSyncMonitor() {
  if (!vsync_monitor_) {
    const auto& ui_task_runner = GetUITaskRunner();
    auto task = [this, ui_task_runner]() {
      vsync_monitor_ = base::VSyncMonitor::Create();
      vsync_monitor_->BindTaskRunner(ui_task_runner);
      vsync_monitor_->Init();
    };
    if (ui_task_runner) {
      ui_task_runner->PostSyncTask([task = std::move(task)]() { task(); });
    } else {
      task();
    }
  }

  return vsync_monitor_;
}

void UIOwner::RequestAnimationFrame(AnimationFrameCallback callback) {
  DCHECK(base::UIThread::GetRunner()->RunsTasksOnCurrentThread());
  if (destroyed_ || !callback) {
    return;
  }
  const auto env = env_;
  if (!env) {
    callback(std::nullopt);
    return;
  }

  base::NapiHandleScope scope(env);
  napi_value receiver = base::NapiUtil::GetReferenceNapiValue(env, js_this_);
  napi_value request_frame;
  if (!receiver ||
      napi_get_named_property(env, receiver, "postAnimationFrameCallback",
                              &request_frame) != napi_ok) {
    FailAnimationFrameRequest(env, std::move(callback));
    return;
  }

  auto pending = std::make_unique<AnimationFrameCallback>(std::move(callback));
  napi_value on_frame;
  if (napi_create_function(env, "onAnimationFrame", NAPI_AUTO_LENGTH,
                           OnAnimationFrame, pending.get(),
                           &on_frame) != napi_ok ||
      napi_add_finalizer(
          env, on_frame, pending.get(),
          [](napi_env env, void* data, void*) {
            delete static_cast<AnimationFrameCallback*>(data);
          },
          nullptr, nullptr) != napi_ok) {
    FailAnimationFrameRequest(env, std::move(*pending));
    return;
  }
  auto* holder = pending.release();

  if (napi_call_function(env, receiver, request_frame, 1, &on_frame, nullptr) !=
      napi_ok) {
    // If ArkTS posted the callback before throwing, consume it here so the
    // late frame cannot complete the request a second time.
    FailAnimationFrameRequest(env, std::move(*holder));
  }
}

void UIOwner::MarkHasUIOperations(UIBase* ui) {
  if (ui->IsRoot()) {
    return;
  }
  layout_changed_nodes_[ui->Sign()] = ui->weak_from_this();
}

void UIOwner::MarkHasUIOperationsBottomUp(UIBase* ui) {
  if (ui->IsRoot()) {
    return;
  }
  UIBase* current = ui;
  if (current->NotifyParent()) {
    while (current != nullptr && !current->IsRoot()) {
      layout_changed_nodes_[current->Sign()] = current->weak_from_this();
      current = current->Parent();
    }
  } else {
    layout_changed_nodes_[ui->Sign()] = ui->weak_from_this();
  }
}

napi_value UIOwner::RequestLayout(napi_env env, napi_callback_info info) {
  napi_value js_this;
  size_t argc = 0;
  napi_get_cb_info(env, info, &argc, nullptr, &js_this, nullptr);

  UIOwner* obj = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!obj) {
    return nullptr;
  }
  obj->RequestLayout();
  return nullptr;
}

napi_value UIOwner::KeyboardStatusChanged(napi_env env,
                                          napi_callback_info info) {
  napi_value js_this;
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

  auto height = base::NapiUtil::ConvertToFloat(env, args[0]);

  UIOwner* obj = nullptr;
  napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
  if (!obj) {
    return nullptr;
  }

  bool is_show = height > 0;

  bool previous_keyboard_transition = obj->is_keyboard_transition_;
  obj->is_keyboard_transition_ = true;
  for (const auto& observer : obj->keyboard_event_observers_) {
    const auto ui = observer.second.lock();
    if (ui != nullptr) {
      if (is_show) {
        ui->OnKeyboardWillShow(height);
      } else {
        ui->OnKeyboardWillHide();
      }
    }
  }
  obj->is_keyboard_transition_ = previous_keyboard_transition;
  return nullptr;
}

void UIOwner::AddKeyboardEventObserver(int32_t sign) {
  if (const auto it = ui_holder_.find(sign); it != ui_holder_.end()) {
    std::weak_ptr<UIBase> weak_ptr(it->second);
    keyboard_event_observers_[sign] = weak_ptr;
  }
}

void UIOwner::RequestLayout() {
  auto* root = reinterpret_cast<UIRoot*>(root_.get());
  if (!root) {
    return;
  }
  NodeManager::Instance().RequestLayout(root->GetProxyNode());
}

void UIOwner::UpdateComponentIdMap(UIBase* ui,
                                   PropBundleHarmony* painting_data) {
  if (ui->Tag() != "component") {
    return;
  }
  ui->SetIsComponent(true);
  const auto& props = painting_data->GetProps();
  if (auto it = props.find("ComponentID"); it != props.end()) {
    const lepus::Value& v = it->second;
    std::string component_id;
    if (v.IsInt32()) {
      component_id = std::to_string(v.Int32());
    } else if (v.IsString()) {
      component_id = v.StdString();
    } else {
      component_id = kDefaultComponentId;
    }
    component_map_[component_id] = ui->Sign();
  }
}

void UIOwner::StartFluencyTrace(int sign, const std::string& scene,
                                const std::string& tag) const {
  if (!env_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_START_FLUENCY_TRACE,
              [&scene, &tag](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("scene", scene);
                ctx.event()->add_debug_annotations("tag", tag);
              });
  auto& fluency_trace_helper = context_->GetFluencyTraceHelper();
  if (!fluency_trace_helper.ShouldSendAllScrollEvent()) {
    return;
  }
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value start =
      base::NapiUtil::GetReferenceNapiValue(env_, js_start_fluency_trace_);
  if (!js_recv || !start) {
    return;
  }

  size_t argc = 5;
  /**
   * 0 - sign int
   * 1 - scene string
   * 2 - tag string
   * 3 - instanceId int
   * 4 - the value of enableLynxScrollFluency in pageconfig double
   */
  napi_value argv[argc];
  napi_create_int32(env_, sign, &argv[0]);
  napi_create_string_latin1(env_, scene.data(), NAPI_AUTO_LENGTH, &argv[1]);
  napi_create_string_latin1(env_, tag.data(), NAPI_AUTO_LENGTH, &argv[2]);
  napi_create_int32(env_, context_->GetInstanceId(), &argv[3]);
  napi_create_double(env_, fluency_trace_helper.GetPageConfigProbability(),
                     &argv[4]);

  napi_value result;
  napi_call_function(env_, js_recv, start, argc, argv, &result);
}

void UIOwner::StopFluencyTrace(int sign) const {
  if (!env_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OWNER_STOP_FLUENCY_TRACE);
  if (!context_->GetFluencyTraceHelper().ShouldSendAllScrollEvent()) {
    return;
  }
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value stop =
      base::NapiUtil::GetReferenceNapiValue(env_, js_stop_fluency_trace_);
  if (!js_recv || !stop) {
    return;
  }

  size_t argc = 1;
  /**
   * 0 - sign int
   */
  napi_value argv[argc];
  napi_create_int32(env_, sign, &argv[0]);

  napi_value result;
  napi_call_function(env_, js_recv, stop, argc, argv, &result);
}

int UIOwner::GetJSNodeType(int sign, const std::string& tag) const {
  if (!env_) {
    return 0;
  }
  auto runnable = [this, &tag]() -> int {
    // napi_ref could be reset to nullptr on ui thread.;

    if (!js_this_) {
      return 0;
    }
    base::NapiHandleScope scope(env_);
    napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
    napi_value get_node_type_func =
        base::NapiUtil::GetReferenceNapiValue(env_, js_get_node_type_);
    if (!js_recv || !get_node_type_func) {
      return 0;
    }

    size_t argc = 1;
    napi_value argv[argc];
    napi_create_string_latin1(env_, tag.data(), NAPI_AUTO_LENGTH, &argv[0]);
    napi_value result;
    napi_call_function(env_, js_recv, get_node_type_func, argc, argv, &result);
    napi_valuetype type;
    napi_typeof(env_, result, &type);
    if (type == napi_undefined) {
      return 0;
    }
    int32_t node_type;
    napi_get_value_int32(env_, result, &node_type);
    return node_type;
  };

  int result;
  context_->PostSyncTaskOnUIThread(
      [&result, runnable = std::move(runnable)]() { result = runnable(); });
  return result;
}

void UIOwner::OnNativeTimingFrame(uint64_t, uint32_t, void* data) {
  std::unique_ptr<std::weak_ptr<DrawEndTimingFrameState>> callback_state(
      static_cast<std::weak_ptr<DrawEndTimingFrameState>*>(data));
  auto state = callback_state->lock();
  auto context = state ? state->context.lock() : nullptr;
  if (!context) {
    return;
  }
  const auto timestamp_us = base::CurrentSystemTimeMicroseconds();
  auto& pipelines = state->pending_pipeline_ids;
  for (const auto& pipeline_id : pipelines) {
    context->MarkPaintEndTiming(pipeline_id, timestamp_us);
  }
  pipelines.clear();
}

void UIOwner::PostDrawEndTimingFrameCallback(
    const tasm::PipelineID& pipeline_id) {
  if (!env_) {
    if (destroyed_ || !context_ || !ark_ui_context_) {
      return;
    }
    auto post_frame_callback = GetPostFrameCallback();
    if (!post_frame_callback) {
      LOGW("Native frame timing requires ArkUI API 18.");
      return;
    }
    if (!draw_end_timing_frame_state_) {
      draw_end_timing_frame_state_ =
          std::make_shared<DrawEndTimingFrameState>(context_);
    }
    auto& pipelines = draw_end_timing_frame_state_->pending_pipeline_ids;
    if (std::find(pipelines.begin(), pipelines.end(), pipeline_id) !=
        pipelines.end()) {
      return;
    }
    pipelines.push_back(pipeline_id);
    if (pipelines.size() > 1) {
      return;
    }
    auto callback_state =
        std::make_unique<std::weak_ptr<DrawEndTimingFrameState>>(
            draw_end_timing_frame_state_);
    auto result = post_frame_callback(ark_ui_context_, callback_state.get(),
                                      OnNativeTimingFrame);
    if (result != 0) {
      pipelines.clear();
      LOGW("Failed to post native ArkUI frame timing callback: " << result);
    } else {
      callback_state.release();
    }
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value post_draw_end_timing_frame_callback =
      base::NapiUtil::GetReferenceNapiValue(
          env_, post_draw_end_timing_frame_callback_);
  if (!js_recv || !post_draw_end_timing_frame_callback) {
    return;
  }
  size_t argc = 1;
  napi_value argv[argc];
  napi_create_string_latin1(env_, pipeline_id.data(), NAPI_AUTO_LENGTH,
                            &argv[0]);

  napi_value result;
  napi_call_function(env_, js_recv, post_draw_end_timing_frame_callback, argc,
                     argv, &result);
}

void UIOwner::OnAvoidKeyboardCallback(float translate_y) const {
  if (!env_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value callback =
      base::NapiUtil::GetReferenceNapiValue(env_, on_avoid_keyboard_callback_);
  if (!js_recv || !callback) {
    return;
  }

  size_t argc = 2;
  /**
   * 0 - translate y
   * 1 - whether this callback is driven by a keyboard transition
   */
  napi_value argv[argc];
  napi_create_double(env_, translate_y, &argv[0]);
  napi_get_boolean(env_, is_keyboard_transition_, &argv[1]);

  napi_value result;
  napi_call_function(env_, js_recv, callback, argc, argv, &result);
}

void UIOwner::OnResourceLoadCallback(const lepus::Value& value) const {
  if (!env_) {
    return;
  }
  base::NapiHandleScope scope(env_);
  napi_value js_recv = base::NapiUtil::GetReferenceNapiValue(env_, js_this_);
  napi_value callback =
      base::NapiUtil::GetReferenceNapiValue(env_, on_resource_load_callback_);
  if (!js_recv || !callback) {
    return;
  }

  size_t argc = 1;
  napi_value argv[argc];
  argv[0] = base::NapiConvertHelper::CreateNapiValue(env_, value);

  napi_value result;
  napi_call_function(env_, js_recv, callback, argc, argv, &result);
}

void UIOwner::AddOrRemoveUIFromExclusiveSet(int32_t sign, bool exclusive) {
  if (exclusive) {
    accessibility_exclusive_.insert(sign);
  } else {
    auto it = accessibility_exclusive_.find(sign);
    if (it != accessibility_exclusive_.end()) {
      accessibility_exclusive_.erase(it);
    }
  }
}

bool UIOwner::ContainAccessibilityExclusiveUI(int32_t sign) {
  auto it = accessibility_exclusive_.find(sign);
  if (it != accessibility_exclusive_.end()) {
    return true;
  }
  return false;
}

void UIOwner::ResetAccessibilityAttrs() {
  for (const auto& [_, ui] : ui_holder_) {
    ui->ResetAccessibilityAttrs();
  }
}

void UIOwner::InitLynxImageConfig(bool enable_image_load_callback,
                                  bool enable_redirect_url) {
  if (image_config_ == nullptr) {
    image_config_ = std::make_unique<LynxImageConfig>();
  }
  image_config_->SetEnableImageLoadCallback(enable_image_load_callback);
  image_config_->SetEnableRedirectUrl(enable_redirect_url);
}

LynxImageConfig* UIOwner::GetLynxImageConfig() const {
  if (image_config_ == nullptr) {
    return nullptr;
  }
  return image_config_.get();
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx
