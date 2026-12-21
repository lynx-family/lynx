// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/renderer/events/touch_event_handler.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "base/include/string/string_number_convert.h"
#include "base/include/value/array.h"
#include "base/include/vector.h"
#include "base/trace/native/trace_event.h"
#include "build/build_config.h"
#include "core/event/custom_event.h"
#include "core/event/event_dispatcher.h"
#include "core/event/keyboard_event.h"
#include "core/event/mouse_event.h"
#include "core/event/pointer_event.h"
#include "core/event/touch_event.h"
#include "core/event/wheel_event.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/dom/vdom/radon/radon_node.h"
#include "core/renderer/dom/vdom/radon/radon_page.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/renderer/page_proxy.h"
#include "core/renderer/pipeline/pipeline_scope.h"
#include "core/renderer/tasm/config.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/renderer/utils/value_utils.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/runtime/lepusng/jsvalue_helper.h"
#include "core/services/feature_count/feature_counter.h"
#include "core/services/replay/replay_controller.h"
#include "third_party/rapidjson/document.h"

#if ENABLE_LEPUSNG_WORKLET
#include "core/renderer/worklet/lepus_component.h"
#include "core/renderer/worklet/lepus_element.h"
#include "core/renderer/worklet/lepus_raf_handler.h"
#include "core/runtime/lepusng/napi/worklet/napi_func_callback.h"
#endif  // ENABLE_LEPUSNG_WORKLET

namespace lynx {
namespace tasm {

#define EVENT_TOUCH_START "touchstart"
#define EVENT_TOUCH_MOVE "touchmove"
#define EVENT_TOUCH_CANCEL "touchcancel"
#define EVENT_TOUCH_END "touchend"
#define EVENT_TAP "tap"
#define EVENT_LONG_PRESS "longpress"

constexpr const static char *kDetail = "detail";

static void AddTimestampProperty(lepus::Dictionary *params,
                                 int64_t timestamp = 0) {
  if (params) {
    BASE_STATIC_STRING_DECL(kTimestamp, "timestamp");
    timestamp = timestamp != 0
                    ? timestamp
                    : std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
    params->SetValue(kTimestamp, timestamp);
  }
}

static event::TouchEventTargetPoints ParseCurrentTargetPoints(
    const lepus::Value &value) {
  event::TouchEventTargetPoints points;
  if (!value.IsArrayOrJSArray()) {
    return points;
  }
  const size_t size = value.GetLength();
  points.reserve(size);
  for (size_t index = 0; index < size; ++index) {
    const auto &entry = value.GetProperty(static_cast<uint32_t>(index));
    if (!entry.IsArrayOrJSArray() || entry.GetLength() < 3 ||
        !entry.GetProperty(0).IsNumber() || !entry.GetProperty(1).IsNumber() ||
        !entry.GetProperty(2).IsNumber()) {
      continue;
    }
    points.push_back(event::TouchEventTargetPoint{
        static_cast<int32_t>(entry.GetProperty(0).Number()),
        static_cast<float>(entry.GetProperty(1).Number()),
        static_cast<float>(entry.GetProperty(2).Number())});
  }
  return points;
}

static Element *GetAttachedElement(const fml::WeakPtr<Element> &element) {
  auto *node = element.get();
  return node && !node->IsDetached() ? node : nullptr;
}

TouchEventHandler::QueuedEventOperation::QueuedEventOperation(
    const EventOperation &operation,
    std::shared_ptr<event::EventListener> listener)
    : target(operation.target_->WeakFromThis()),
      current_target(operation.current_target_->WeakFromThis()),
      handler(operation.handler_ ? operation.handler_->GetWeakPtr()
                                 : fml::WeakPtr<EventHandler>()),
      listener(std::move(listener)),
      phase(operation.GetEventPhase()),
      global_event(operation.global_event_) {}

bool TouchEventHandler::QueuedEventOperation::HasLiveCallback() const {
  return global_event || handler || (listener && !listener->removed());
}

bool TouchEventHandler::AppendFiberEventListeners(Element *target,
                                                  Element *current_target,
                                                  const std::string &event_name,
                                                  bool capture,
                                                  QueuedEventOps &event_ops) {
  auto *listeners = current_target->GetEventListenerMap()->Find(event_name);
  if (!listeners) {
    return false;
  }

  bool is_catch = false;
  for (const auto &listener : *listeners) {
    if (listener->removed()) {
      continue;
    }
    // FiberAddEvent also installs bridge listeners for legacy handlers. Only
    // collect the listener types registered by FiberAddEventListener here.
    if (listener->type() == event::EventListener::Type::kClosureEventListener) {
      if (static_cast<event::ClosureEventListener *>(listener.get())
              ->closure_type() !=
          event::ClosureEventListener::ClosureType::kClient) {
        continue;
      }
    } else if (listener->type() !=
               event::EventListener::Type::kLepusClosureEventListener) {
      continue;
    }
    const auto &options = listener->GetOptions();
    if (options.IsGlobal() || options.IsCapture() != capture) {
      continue;
    }
    event_ops.emplace_back(
        EventOperation(listener.get(), target, current_target), listener);
    is_catch |= options.IsCatch();
  }
  return is_catch;
}

TouchEventHandler::TouchEventHandler(
    NodeManager *node_manager,
    runtime::ContextProxy::Delegate &context_proxy_delegate,
    bool support_component_js, bool use_lepus_ng, const std::string &version)
    : node_manager_(node_manager),
      context_proxy_delegate_(context_proxy_delegate),
      support_component_js_(support_component_js),
      use_lepus_ng_(use_lepus_ng),
      version_(version),
      current_touches_(lepus_value(lepus::CArray::Create())) {
#if ENABLE_LEPUSNG_WORKLET
  task_handler_ = std::make_shared<worklet::LepusApiHandler>();
#endif  // ENABLE_LEPUSNG_WORKLET
  LOGI("TouchEventHandler init: support_component_js_: "
       << (support_component_js_ ? "true" : "false")
       << "; use_lepus_ng_: " << (use_lepus_ng_ ? "true" : "false"));
  if (!support_component_js_) {
    // Report the situation where support_component_js_=false. If no online
    // templates rely on this behavior, this flag will be removed in the future.
    report::FeatureCounter::Instance()->Count(
        report::LynxFeature::CPP_DISABLE_SUPPORT_COMPONENT_JS);
  }
}

void TouchEventHandler::HandleEventOperations(TemplateAssembler *tasm,
                                              EventContext &context,
                                              const EventOpsVector &ops) {
  bool stop_immediate_propagation = false;
  const EventOperation *stop_propagation_op = nullptr;
  for (size_t i = 0; i < ops.size(); ++i) {
    const auto &op = ops[i];
    bool is_js_event = true;
    // js global event handler is nullptr
    if (op.handler_) {
      is_js_event = op.handler_->is_js_event();
    }
    if (context.event_name == EVENT_TOUCH_END && i == ops.size() - 1) {
      need_erase_touches_ = true;
    }
    const lepus_value &params =
        context.get_event_params(op.target_, op.current_target_, is_js_event);
    if (op.global_event_) {
      SendGlobalEvent(tasm, context.event_type, context.event_name, params);
    } else {
      // trigger jsb event
      if (op.handler_->is_piper_event()) {
        TriggerLepusBridgesAsync(context.event_type, tasm, context.event_name,
                                 *(op.handler_->piper_event_vec()));
        continue;
      }

      if (stop_immediate_propagation ||
          (stop_propagation_op &&
           !stop_propagation_op->IsSameTargetAndEventPhase(op))) {
        continue;
      }

      if (!op.handler_->is_js_event() && use_lepus_ng_) {
        EventResult result = FireElementWorklet(
            context, op.current_target_->ParentComponentIdString(),
            op.current_target_->ParentComponentEntryName(), tasm, op.handler_,
            params, op.current_target_->impl_id());
        if (static_cast<int>(result) &
            static_cast<int>(EventResult::kStopImmediatePropagationBit)) {
          // If stopImmediatePropagation() is invoked during one such call, no
          // remaining listeners will be called, either on that element or any
          // other element.
          stop_immediate_propagation = true;
        } else if (static_cast<int>(result) &
                   static_cast<int>(EventResult::kStopPropagationBit)) {
          // stopPropagation() prevents further propagation of the current event
          // in the capturing and bubbling phases.
          stop_propagation_op = &op;
        }
        continue;
      }

      if (tasm->page_proxy()->element_manager()->IsAirModeFiberEnabled()) {
        FireEventForAir(tasm, context.event_type, context.page_name,
                        op.handler_, op.target_, op.current_target_, params);
      } else {
        FireEvent(context.event_type, context.page_name, op.handler_,
                  op.target_, op.current_target_, params);
      }
    }
  }
}

void TouchEventHandler::HandleTouchEvent(TemplateAssembler *tasm,
                                         const std::string &page_name,
                                         const std::string &name,
                                         const EventInfo &info) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_HANDLE_TOUCH_EVENT,
              [&page_name, &name, instance_id = tasm->GetInstanceId()](
                  lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("page_name", page_name);
                ctx.event()->add_debug_annotations("name", name);
                ctx.event()->add_debug_annotations(INSTANCE_ID,
                                                   std::to_string(instance_id));
              });
  LOGI("HandleTouchEvent page:" << page_name << " ;event: " << name
                                << " tag:" << info.tag
                                << " ;multiFinger:" << info.is_multi_finger);
  if (tasm == nullptr || tasm->page_proxy() == nullptr) {
    LOGE("HandleTouchEvent error: tasm or page is null.");
    return;
  }

  if (tasm->EnableEventHandleRefactor()) {
    if (info.is_multi_finger) {
      event::EventDispatcher::DispatchTouchEventBatch(
          name, info.params, info.timestamp,
          [tasm](int tag) -> event::EventTarget * {
            auto *manager = tasm->page_proxy()->element_manager().get();
            return manager ? manager->node_manager()->Get(tag) : nullptr;
          },
          [tasm]() -> event::TouchEventState * {
            auto *manager = tasm->page_proxy()->element_manager().get();
            return manager ? manager->GetTouchEventState() : nullptr;
          });
    } else {
      auto target = node_manager_->Get(info.tag);
      if (!target) {
        LOGE("HandleTouchEvent error: the target is null.");
        return;
      }
      auto event = fml::MakeRefCounted<event::TouchEvent>(
          name, info.x, info.y, info.page_x, info.page_y, info.client_x,
          info.client_y, info.timestamp, info.current_target_points);
      event::EventDispatcher::DispatchEvent(*target, std::move(event));
    }
    return;
  }

  const auto &f = [this, name](const auto &chain, const auto &option,
                               bool &long_press_consumed) {
    if (name == EVENT_TOUCH_START) {
      // TODO(hexionghui): Fix the problem: When one finger is long pressed and
      // one finger is tapped, the tap event will be triggered after the long
      // press is released.
      long_press_consumed = false;
    }
    EventOpsVector ops;
    // TODO(hexionghui): Unify the logic of tap and click: When the long press
    // event is not bound, the tap and click events are triggered after the long
    // press, otherwise do not trigger the tap end click events.
    if (long_press_consumed && name == EVENT_TAP) {
      LOGI("Lynx Send Tap Event failed, longpress consumed");
      return ops;
    }
    const auto &consume = HandleEventInternal(chain, name, option, ops);
    if (name == EVENT_LONG_PRESS) {
      long_press_consumed = consume;
    }
    return ops;
  };

  EventContext context = {
      .event_type = EventType::kTouch,
      .event_name = name,
      .page_name = page_name,
      .option = {.bubbles_ = true,
                 .composed_ = true,
                 .capture_phase_ = true,
                 .lepus_event_ = false,
                 .from_frontend_ = false},
      .get_event_params = [this, &name, &info](Element *target,
                                               Element *current_target,
                                               bool is_js_event) {
        return GetTouchEventParam(name, target, current_target, info,
                                  is_js_event);
      }};

  if (info.is_multi_finger) {
    need_erase_touches_ = false;
    for (auto events : *info.params.Table()) {
      int tag = std::stoi(events.first.str());
      const auto &chain = GenerateResponseChain(
          tasm ? tasm->page_proxy() : nullptr, tag, context.option);
      auto ops = f(chain, context.option, long_press_consumed_);
      HandleEventOperations(tasm, context, ops);
    }
    if (name == EVENT_TOUCH_CANCEL) {
      current_touches_ = lepus_value(lepus::CArray::Create());
    }
  } else {
    const auto &chain = GenerateResponseChain(
        tasm ? tasm->page_proxy() : nullptr, info.tag, context.option);
    auto ops = f(chain, context.option, long_press_consumed_);
    HandleEventOperations(tasm, context, ops);
  }

  return;
}

/**

  Handle a gesture event, using worklet
* @param tasm A pointer to the TemplateAssembler object
* @param name The name of the gesture event
* @param tag The unique identifier for the target element
* @param gesture_id The id for the gesture event
* @param param The Lepus script / object associated with the gesture event
*/
void TouchEventHandler::HandleGestureEvent(TemplateAssembler *tasm,
                                           const base::String &name, int tag,
                                           int gesture_id,
                                           const lepus::Value &params) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_HANDLE_GESTURE_EVENT, "name",
              name.str());
  // Check if tasm and page is not null
  if (!tasm || !tasm->page_proxy()) {
    LOGE("HandleGestureEvent error: tasm or page is null.");
    return;
  }

  const bool is_rts_like = tasm->IsRTS() || tasm->IsRTS2Native();
  if (!use_lepus_ng_ && !is_rts_like) {
    LOGE("HandleGestureEvent error: not use lepus ng.");
    return;
  }

  const auto &client = tasm->page_proxy()->element_manager();

  // Ensure that the element manager and node manager are not null.
  if (!client || !client->node_manager()) {
    LOGE("Element manager is null");
    return;
  }

  // Get the target element
  Element *target_node = node_manager_->Get(tag);
  if (!target_node) {
    LOGE("HandleGestureEvent error: target_node is null.");
    return;
  }

  // Retrieve the gesture detector for the specified gesture ID.
  const auto &gesture_map = target_node->gesture_map();
  const auto &gesture_detector = gesture_map.find(gesture_id);
  if (gesture_detector == gesture_map.end()) {
    LOGE("Gesture detector not found for id" << gesture_id);
    return;
  }

  // Retrieve the list of gesture callbacks for the gesture detector.
  const auto &gesture_callbacks = gesture_detector->second->gesture_callbacks();
  if (gesture_callbacks.empty()) {
    LOGE("No gesture callbacks defined for gesture detector with id "
         << gesture_id);
    return;
  }

  // Find the gesture callback with the specified name.
  const auto &it = std::find_if(
      gesture_callbacks.begin(), gesture_callbacks.end(),
      [&name](const auto &callback) { return callback.name_ == name; });
  if (it == gesture_callbacks.end()) {
    LOGE("Gesture callback with name " << name.str() << " not found");
    return;
  }

  EventContext context = {.event_type = EventType::kGesture,
                          .event_name = name.str(),
                          .page_name = "",
                          .option = {.bubbles_ = false,
                                     .composed_ = false,
                                     .capture_phase_ = false,
                                     .lepus_event_ = true,
                                     .from_frontend_ = false}};
  const auto gesture_params =
      GetCustomEventParam(name.str(), "params", context.option, target_node,
                          target_node, params, false);

  if (is_rts_like) {
    if (it->ctx_ == nullptr || !it->lepus_function_.IsCallable()) {
      LOGE("RTS gesture callback is invalid.");
      return;
    }
    it->ctx_->CallClosure(it->lepus_function_, gesture_params);
    return;
  }

  std::unique_ptr<EventHandler> handler = nullptr;
  BASE_STATIC_STRING_DECL(kGesture, "Gesture");
  if (tasm->EnableFiberArch()) {
    handler = std::make_unique<EventHandler>(kGesture, name, it->lepus_object_,
                                             it->ctx_);
    EnsureGestureManager(it->ctx_);
  } else {
    handler = std::make_unique<EventHandler>(kGesture, name, it->lepus_script_,
                                             it->lepus_function_);
  }
  FireElementWorklet(context, target_node->ParentComponentIdString(),
                     target_node->ParentComponentEntryName(), tasm,
                     handler.get(), gesture_params, target_node->impl_id());
}

void TouchEventHandler::HandleCustomEvent(TemplateAssembler *tasm,
                                          const std::string &name, int tag,
                                          const lepus::Value &params,
                                          const std::string &pname) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_HANDLE_CUSTOM_EVENT,
              [&name, instance_id = tasm->GetInstanceId()](
                  lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("name", name);
                ctx.event()->add_debug_annotations(INSTANCE_ID,
                                                   std::to_string(instance_id));
              });
  LOGI("SendCustomEvent event name:" << name << " tag:" << tag);

  if (tasm == nullptr || tasm->page_proxy() == nullptr) {
    LOGE("HandleCustomEvent error: tasm or page is null.");
    return;
  }

  if (tasm->EnableEventHandleRefactor()) {
    auto target = node_manager_->Get(tag);
    if (!target) {
      LOGE("HandleCustomEvent error: the target is null.");
      return;
    }
    int64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    auto event =
        fml::MakeRefCounted<event::CustomEvent>(name, params, pname, timestamp);
    if (base::Version(version_) < base::Version(LYNX_VERSION_2_1)) {
      event->set_enable_legacy_native_event_param(true);
    }
    event::EventDispatcher::DispatchEvent(*target, std::move(event));
    return;
  }

  EventOption option = {.bubbles_ = false,
                        .composed_ = false,
                        .capture_phase_ = false,
                        .lepus_event_ = false,
                        .from_frontend_ = false};
  EventOpsVector ops;
  const auto &chain =
      GenerateResponseChain(tasm ? tasm->page_proxy() : nullptr, tag, option);
  HandleEventInternal(chain, name, option, ops);
  EventContext context = {
      .event_type = EventType::kCustom,
      .event_name = name,
      .page_name = "",
      .option = option,
      .get_event_params = [this, &name, &pname, &option, &params](
                              Element *target, Element *current_target,
                              bool is_js_event) {
        return GetCustomEventParam(name, pname, option, target, current_target,
                                   params, is_js_event);
      }};
  HandleEventOperations(tasm, context, ops);
  return;
}

bool TouchEventHandler::HandlePseudoStatusesChanged(
    const std::vector<event::PseudoStatusChange> &changes) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_HANDLE_PSEUDO_STATUS_CHANGED);
  struct Target {
    fml::RefPtr<Element> element;
    const event::PseudoStatusChange *change;
    PseudoState previous_state;
  };
  std::vector<Target> targets;
  targets.reserve(changes.size());
  for (const auto &change : changes) {
    if (change.pre_status == change.current_status) {
      continue;
    }
    auto *element = node_manager_->Get(change.id);
    if (!element) {
      continue;
    }
    targets.push_back({fml::RefPtr<Element>(element), &change,
                       element->data_model()->GetPseudoState()});
    // Persist the complete response chain before any selector is evaluated.
    // SetPseudoState would synchronously refresh Radon styles here.
    element->data_model()->raw_set_pseudo_state(change.current_status);
  }

  bool needs_resolve = false;
  std::unordered_set<RadonNode *> pending_nodes;
  for (const auto &target : targets) {
    needs_resolve |= target.element->InvalidatePseudoStatus(
        target.change->pre_status, target.change->current_status,
        target.previous_state, &pending_nodes);
  }

  // Collect every affected Radon node before refreshing any styles. Sorting
  // only the response chain is insufficient: an ancestor's invalidation may
  // reach a descendant before its parent updates inherited custom properties.
  std::vector<RadonNode *> nodes(pending_nodes.begin(), pending_nodes.end());
  if (nodes.size() > 1) {
    std::unordered_map<RadonBase *, size_t> depths;
    std::vector<RadonBase *> ancestors;
    for (auto *node : nodes) {
      auto *ancestor = static_cast<RadonBase *>(node);
      while (ancestor && depths.find(ancestor) == depths.end()) {
        ancestors.push_back(ancestor);
        ancestor = ancestor->Parent();
      }
      size_t depth = ancestor ? depths.at(ancestor) : 0;
      while (!ancestors.empty()) {
        depths.emplace(ancestors.back(), ++depth);
        ancestors.pop_back();
      }
    }
    std::sort(nodes.begin(), nodes.end(), [&depths](auto *lhs, auto *rhs) {
      return depths.at(lhs) < depths.at(rhs);
    });
  }

  bool radon_styles_changed = false;
  for (auto *node : nodes) {
    radon_styles_changed |= node->RefreshStyle();
  }
  if (radon_styles_changed) {
    nodes.front()->page_proxy()->element_manager()->SetNeedsLayout();
    needs_resolve = true;
  }
  return needs_resolve;
}

void TouchEventHandler::FireEvent(const EventType &type,
                                  const std::string &page_name,
                                  const EventHandler *handler,
                                  const Element *target,
                                  const Element *current_target,
                                  const lepus::Value &params) const {
  uint64_t trace_flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_FIRE_EVENT,
              [trace_flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(trace_flow_id);
              });

  bool in_component = current_target->InComponent();
  if (!support_component_js_ || !in_component) {
    SendPageEvent(type, page_name, handler->name().str(),
                  handler->function().str(), params, trace_flow_id);
  } else {
    PublishComponentEvent(type, current_target->ParentComponentIdString(),
                          handler->name().str(), handler->function().str(),
                          params, trace_flow_id);
  }
}

void TouchEventHandler::FireEventForAir(TemplateAssembler *tasm,
                                        const EventType &type,
                                        const std::string &page_name,
                                        const EventHandler *handler,
                                        const Element *target,
                                        const Element *current_target,
                                        const lepus::Value &params) const {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_FIRE_EVENT_FOR_AIR);

  // In Air Mode, page/component's event triggered by specific lepus function.
  bool in_component = current_target->InComponent();
  auto vmContext = tasm->FindEntry(DEFAULT_ENTRY_NAME)->GetVm();
  auto *parentComponent = current_target->GetParentComponentElement();
  if (!in_component) {
    LOGI("lynx_air, SendPageEvent, event_name="
         << handler->name().str() << ", handler=" << handler->function().str());
    if (parentComponent) {
      BASE_STATIC_STRING_DECL(kCallPageEvent, "$callPageEvent");
      vmContext->Call(kCallPageEvent, lepus_value(handler->function()), params,
                      lepus::Value(parentComponent->impl_id()));
    }
  } else {
    BASE_STATIC_STRING_DECL(kCallComponentEvent, "$callComponentEvent");
    vmContext->Call(kCallComponentEvent,
                    lepus::Value(parentComponent->impl_id()),
                    lepus_value(handler->function()), params,
                    lepus::Value(target->impl_id()));
  }
}

void TouchEventHandler::ApplyEventTargetParams(lepus::DictionaryPtr params,
                                               const Element *target,
                                               const Element *current_target,
                                               bool is_js_event) const {
  if (!params || !target || !current_target) {
    return;
  }

  AddTimestampProperty(params.get());

  BASE_STATIC_STRING_DECL(kTarget, "target");
  params->SetValue(
      kTarget, GetTargetInfo(target->impl_id(), target->data_model(), target,
                             is_js_event));

  BASE_STATIC_STRING_DECL(kCurrentTarget, "currentTarget");
  params->SetValue(kCurrentTarget, GetTargetInfo(current_target->impl_id(),
                                                 current_target->data_model(),
                                                 current_target, is_js_event));
}

void TouchEventHandler::HandleBubbleEvent(TemplateAssembler *tasm,
                                          const std::string &page_name,
                                          const std::string &name, int tag,
                                          lepus::DictionaryPtr params) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_HANDLE_BUBBLE_EVENT, "page_name",
              page_name, "name", name);
  LOGI("HandleBubbleEvent page:" << page_name << " ;event: " << name
                                 << " tag:" << tag);
  if (tasm == nullptr || tasm->page_proxy() == nullptr) {
    LOGE("HandleBubbleEvent error: tasm or page is null.");
    return;
  }
  // HandleTouchEvent will handle tap and long press event,
  // use EVENT_TOUCH_START to reset long press state,
  // but no touch event on PC,
  // so need to use the mousedown event to reset long press state.
  if (name.compare("mousedown") == 0) {
    long_press_consumed_ = false;
    // On PC, a tap triggers both the `mouseclick` and `tap` events, while a
    // long press triggers both the `mouselongpress` and `longpress` events.
    // Because the mini-program pushes all the new event logic by default, and
    // only `MouseEvent` is triggered on PC (no `TouchEvent` is triggered), the
    // `tap` event cannot be triggered after a long press. Therefore, we need to
    // reset the page's touch-event long press state accordingly.
    tasm->page_proxy()
        ->element_manager()
        ->GetTouchEventState()
        ->long_press_consumed = false;
  }
#if defined(OS_WIN) || defined(OS_MAC) || defined(OS_LINUX)
  const bool is_pointer_event =
      name == "pointerdown" || name == "pointermove" || name == "pointerup" ||
      name == "pointercancel" || name == "pointerenter" ||
      name == "pointerleave" || name == "pointerover" || name == "pointerout";
  if (is_pointer_event) {
    if (!tasm->EnableEventHandleRefactor()) {
      return;
    }
    BASE_STATIC_STRING_DECL(kType, "type");
    BASE_STATIC_STRING_DECL(kTimestamp, "timestamp");
    params->SetValue(kType, name);
    int64_t pointer_timestamp = 0;
    const auto &timestamp = params->GetValue(kTimestamp);
    if (timestamp.IsNumber()) {
      pointer_timestamp = static_cast<int64_t>(timestamp.Number());
    }
    auto target = node_manager_->Get(tag);
    if (!target) {
      LOGE("HandleBubbleEvent error: the target is null.");
      return;
    }
    auto pointer_event = fml::MakeRefCounted<event::PointerEvent>(
        name, lepus::Value(params), pointer_timestamp);
    auto related_target =
        node_manager_->Get(pointer_event->related_target_sign());
    if (related_target) {
      pointer_event->set_related_target(related_target->GetWeakTarget());
    }
    event::EventDispatcher::DispatchEvent(*target, std::move(pointer_event));
    return;
  }
#endif
  if (tasm->EnableEventHandleRefactor()) {
    auto *target = node_manager_->Get(tag);
    if (!target) {
      LOGE("HandleBubbleEvent error: the target is null.");
      return;
    }
    fml::RefPtr<event::Event> bubble_event;
    const lepus::Value event_param(params);
    if (name == "wheel") {
      bubble_event = fml::MakeRefCounted<event::WheelEvent>(name, event_param);
    } else if (name == "keydown" || name == "keyup") {
      bubble_event =
          fml::MakeRefCounted<event::KeyboardEvent>(name, event_param);
    } else if (name.compare(0, 5, "mouse") == 0 || name == "zoom") {
      bubble_event = fml::MakeRefCounted<event::MouseEvent>(name, event_param);
    } else {
      bubble_event = fml::MakeRefCounted<event::Event>(
          name, event::Event::EventType::kBubbleEvent,
          event::Event::Capture::kYes, event::Event::Bubbles::kYes,
          event::Event::Cancelable::kYes, event::Event::ComposedMode::kScoped,
          event_param);
    }
    event::EventDispatcher::DispatchEvent(*target, std::move(bubble_event));
    return;
  }

  bool bubbles = true;
  // According to the W3C specification, the `mouseenter` and `mouseleave`
  // events do not bubble. Therefore, bubbling needs to be disabled. See:
  // https://developer.mozilla.org/en-US/docs/Web/API/Element/mouseenter_event
  // https://developer.mozilla.org/en-US/docs/Web/API/Element/mouseleave_event
  if (name.compare("mouseenter") == 0 || name.compare("mouseleave") == 0) {
    bubbles = false;
  }

  EventContext context = {
      .event_type = EventType::kBubble,
      .event_name = name,
      .page_name = page_name,
      .option = {.bubbles_ = bubbles,
                 .composed_ = true,
                 .capture_phase_ = true,
                 .lepus_event_ = false,
                 .from_frontend_ = false},
      .get_event_params = [this, &params](Element *target,
                                          Element *current_target,
                                          bool is_js_event) {
        ApplyEventTargetParams(params, target, current_target, is_js_event);
        return lepus::Value::Clone(lepus::Value(params));
      }};
  const auto &chain = GenerateResponseChain(tasm ? tasm->page_proxy() : nullptr,
                                            tag, context.option);
  EventOpsVector ops;
  HandleEventInternal(chain, name, context.option, ops);
  HandleEventOperations(tasm, context, ops);
}

void TouchEventHandler::CallJSFunctionInLepusEvent(
    const std::string &component_id, const std::string &name,
    const lepus::Value &params) {
#if ENABLE_LEPUSNG_WORKLET
  auto args = lepus::CArray::Create();
  args->emplace_back(component_id);
  args->emplace_back(name);
  // info be ShallowCopy first to avoid to be marked const.
  args->emplace_back(lepus_value::ShallowCopy(params));
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypeCallJSFunctionInLepusEvent,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(lepus::Value(std::move(args))));
  context_proxy_delegate_.DispatchMessageEvent(std::move(event));
#endif
}

void TouchEventHandler::HandleTriggerComponentEvent(
    TemplateAssembler *tasm, const std::string &event_name,
    const lepus::Value &data) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_TRIGGER_COMPONENT_EVENT, "name",
              event_name);
  LOGI("HandleTriggerComponentEvent event: " << event_name);
  if (tasm == nullptr || tasm->page_proxy() == nullptr) {
    LOGE("TriggerComponentEvent error: page is null.");
    return;
  }
  auto page = tasm->page_proxy();
  if (!data.IsObject()) {
    LOGE("TriggerComponentEvent error: data is not table.");
    return;
  }

  BASE_STATIC_STRING_DECL(kEventDetail, "eventDetail");
  BASE_STATIC_STRING_DECL(kComponentId, "componentId");
  lepus_value msg = data.GetProperty(kEventDetail);
  lepus_value component_id = data.GetProperty(kComponentId);
  std::string id = component_id.IsString() ? component_id.StdString() : "";
  if (id.empty()) {
    LOGE("TriggerComponentEvent error: not set component id.");
    return;
  }

  bool bubbles = false;
  bool composed = false;
  bool capture_phase = false;
  BASE_STATIC_STRING_DECL(kEventOption, "eventOption");
  if (data.Contains(kEventOption)) {
    lepus_value ops = data.GetProperty(kEventOption);
    if (ops.IsObject()) {
      BASE_STATIC_STRING_DECL(kBubbles, "bubbles");
      if (auto v = ops.GetProperty(kBubbles); v.IsBool()) {
        bubbles = v.Bool();
      }
      BASE_STATIC_STRING_DECL(kComposed, "composed");
      if (auto v = ops.GetProperty(kComposed); v.IsBool()) {
        composed = v.Bool();
      }
      BASE_STATIC_STRING_DECL(kCapturePhase, "capturePhase");
      if (auto v = ops.GetProperty(kCapturePhase); v.IsBool()) {
        capture_phase = v.Bool();
      }
    }
  }

  Element *component_element = nullptr;
  // In radon diff, execute HandleTriggerComponent, use Radon Node to find
  // Element. This is because in the list, there are currently some situations
  // where the component element corresponding to the Component ID is a wild
  // pointer, and the root cause has not yet been identified, so it is changed
  // to use Radon Node to find the Element. This avoids the occasional crash
  // online. After the root cause is found, change back to the original logic.
  // And NoDiff maintains the original logic.
  if (tasm->EnableFiberArch()) {
    component_element = page->ComponentElementWithStrId(id);
  } else {
    int64_t long_id;
    constexpr const static int kBase = 10;
    if (!base::StringToInt(id, long_id, kBase)) {
      return;
    }
    RadonComponent *component =
        page->ComponentWithId(static_cast<int>(long_id));
    // Enabling devtool will re-add elements to the component where the element
    // has been removed, resulting in inconsistent performance between opening
    // devtool and closing devtool when removeComponentElement is on. Therefore,
    // we add NeedsElement judgment to align.
    if (component == nullptr || component->element() == nullptr ||
        !component->NeedsElement()) {
      LOGE(
          "TriggerComponentEvent error: can not find the specific component or "
          "the element of the radon component is empty.");
      return;
    }
    component_element = component->element();
  }

  if (component_element == nullptr) {
    LOGE("TriggerComponentEvent error: can not find component.");
    return;
  }

  if (tasm->EnableEventHandleRefactor()) {
    int64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    auto event = fml::MakeRefCounted<event::CustomEvent>(
        event_name, msg, "detail", timestamp,
        static_cast<event::Event::Capture>(capture_phase),
        static_cast<event::Event::Bubbles>(bubbles),
        event::Event::Cancelable::kYes,
        static_cast<event::Event::ComposedMode>(composed),
        event::Event::PhaseType::kNone,
        base::Version(version_) < base::Version(LYNX_VERSION_1_6));
    event->set_from_frontend(true);
    auto page_config = tasm->GetPageConfig();
    if (page_config) {
      event->set_enable_frontend_custom_event_bubble_compatible(
          page_config->GetEnableFrontendCustomEventBubbleCompatible());
    }
    event::EventDispatcher::DispatchEvent(*component_element, std::move(event));
    return;
  }

  EventOption option{bubbles, composed, capture_phase, .lepus_event_ = false,
                     .from_frontend_ = true};
  EventOpsVector ops;
  const auto &chain = GenerateResponseChain(page, component_element, option);
  HandleEventInternal(chain, event_name, option, ops);
  EventContext context = {
      .event_type = EventType::kComponent,
      .event_name = event_name,
      .page_name = "",
      .option = option,
      .get_event_params = [this, &event_name, &option, &msg](
                              Element *target, Element *current_target,
                              bool is_js_event) {
        return GetCustomEventParam(event_name, kDetail, option, target,
                                   current_target, msg, is_js_event);
      }};
  HandleEventOperations(tasm, context, ops);
  return;
}

void TouchEventHandler::HandleJSCallbackLepusEvent(const int64_t callback_id,
                                                   TemplateAssembler *tasm,
                                                   const lepus::Value &data) {
#if ENABLE_LEPUSNG_WORKLET
  task_handler_->InvokeWithTaskID(callback_id, data, tasm);
#endif
}

ResponseChainVector TouchEventHandler::GenerateResponseChain(
    PageProxy *proxy, int tag, const EventOption &option) {
  // Should always return variable chain to make NRVO work.
  ResponseChainVector chain;
  Element *target_node = node_manager_->Get(tag);

  if (target_node == nullptr) {
    return chain;
  }

  // If the element is currently in the detached state, then do not
  // generate the corresponding chain.
  if (target_node->IsDetached()) {
    LOGE(
        "TouchEventHandler::GenerateResponseChain failed since the target node "
        << target_node->GetTag().str()
        << " with sign: " << target_node->impl_id() << " is detached.");
    return chain;
  }

  if (option.bubbles_) {
    while (target_node != nullptr) {
      chain.push_back(target_node);

      // TODO(songshourui.null): When using RadonDiff + RadonElement, the fixed
      // element must be root's child and the chain will not contain the
      // elements between root and fixed element. However, when using RadonDiff
      // + FiberElement, fixed element's postion will not be changed and the
      // chain will contain the elements between root and fixed element. Thus,
      // when in radon arch, to avoid break, we need to
      // stop the while loop when target node is fixed. And the following code
      // will be removed when there is no RadonDiff online. Not that we can add
      // a bubble_parent interface to the Element class. Then RadonElement can
      // return parent by default, while FiberElement implements compatible
      // logic. This approach avoids the need to modify the TouchEventHandler
      // itself.
      if (target_node->IsRadonArch() && target_node->is_fixed()) {
        auto root = proxy != nullptr && proxy->element_manager() != nullptr
                        ? proxy->element_manager()->root()
                        : nullptr;
        if (root != nullptr && target_node != root) {
          chain.emplace_back(root);
        }
        break;
      }

      target_node = static_cast<Element *>(target_node->parent());
    }
  } else {
    chain.push_back(target_node);
  }
  return chain;
}

ResponseChainVector TouchEventHandler::GenerateResponseChain(
    PageProxy *proxy, Element *component, const EventOption &option) {
  // Should always return variable chain to make NRVO work.
  ResponseChainVector chain;
  if (component == nullptr) {
    return chain;
  }

  // If the element is currently in the detached state, then do not
  // generate the corresponding chain.
  if (component->IsFiberArch() && component->IsDetached()) {
    LOGE(
        "TouchEventHandler::GenerateResponseChain failed since the component "
        "with sign: "
        << component->impl_id() << " is detached.");
    return chain;
  }

  chain.push_back(component);

  auto *root_component = component->GetParentComponentElement();
  auto *current_node = component;

  while (current_node != nullptr) {
    auto *next_node = current_node->parent();
    if (!next_node || current_node == next_node) {
      break;
    }

    current_node = next_node;

    if (current_node == root_component && !option.composed_) {
      break;
    }

    if (current_node->GetParentComponentElement() != root_component &&
        !option.composed_) {
      continue;
    }

    chain.push_back(current_node);
  }

  return chain;
}

lepus::Value TouchEventHandler::GetTouchEventParam(
    const base::String &handler, const Element *target,
    const Element *current_target, const EventInfo &info,
    bool is_js_event) const {
  if (info.is_multi_finger) {
    return GetTouchEventParam(handler, target, current_target, info.params,
                              is_js_event, info.timestamp);
  } else {
    return GetTouchEventParam(handler, target, current_target, info.x, info.y,
                              info.client_x, info.client_y, info.page_x,
                              info.page_y, is_js_event, info.timestamp,
                              info.current_target_points);
  }
}

lepus::Value TouchEventHandler::GetTouchEventParam(
    const base::String &handler, const Element *target,
    const Element *current_target, float x, float y, float client_x,
    float client_y, float page_x, float page_y, bool is_js_event,
    int64_t timestamp,
    const event::TouchEventTargetPoints &current_target_points) const {
  BASE_STATIC_STRING_DECL(kType, "type");
  BASE_STATIC_STRING_DECL(kTarget, "target");
  BASE_STATIC_STRING_DECL(kCurrentTarget, "currentTarget");
  BASE_STATIC_STRING_DECL(kX, "x");
  BASE_STATIC_STRING_DECL(kY, "y");
  BASE_STATIC_STRING_DECL(kDetail, "detail");
  BASE_STATIC_STRING_DECL(kPageX, "pageX");
  BASE_STATIC_STRING_DECL(kPageY, "pageY");
  BASE_STATIC_STRING_DECL(kClientX, "clientX");
  BASE_STATIC_STRING_DECL(kClientY, "clientY");
  BASE_STATIC_STRING_DECL(kCurrentTargetX, "currentTargetX");
  BASE_STATIC_STRING_DECL(kCurrentTargetY, "currentTargetY");
  BASE_STATIC_STRING_DECL(kIdentifier, "identifier");
  BASE_STATIC_STRING_DECL(kTouches, "touches");
  BASE_STATIC_STRING_DECL(kChangedTouches, "changedTouches");

  auto dict = lepus::Dictionary::Create();
  dict.get()->SetValue(kType, handler);
  AddTimestampProperty(dict.get(), timestamp);
  dict.get()->SetValue(
      kTarget, GetTargetInfo(target->impl_id(), target->data_model(), target,
                             is_js_event));
  dict.get()->SetValue(
      kCurrentTarget,
      GetTargetInfo(current_target->impl_id(), current_target->data_model(),
                    current_target, is_js_event));

  const float layouts_unit_per_px =
      current_target->element_manager()->GetLynxEnvConfig().LayoutsUnitPerPx();
  auto detail = lepus::Dictionary::Create();
  detail.get()->SetValue(kX, page_x / layouts_unit_per_px);
  detail.get()->SetValue(kY, page_y / layouts_unit_per_px);

  dict.get()->SetValue(kDetail, std::move(detail));

  auto touch = lepus::Dictionary::Create();
  touch.get()->SetValue(kPageX, page_x / layouts_unit_per_px);
  touch.get()->SetValue(kPageY, page_y / layouts_unit_per_px);
  touch.get()->SetValue(kClientX, client_x / layouts_unit_per_px);
  touch.get()->SetValue(kClientY, client_y / layouts_unit_per_px);

  touch.get()->SetValue(kX, x / layouts_unit_per_px);
  touch.get()->SetValue(kY, y / layouts_unit_per_px);
  for (const auto &point : current_target_points) {
    if (point.element_id == current_target->impl_id()) {
      touch.get()->SetValue(kCurrentTargetX, point.x / layouts_unit_per_px);
      touch.get()->SetValue(kCurrentTargetY, point.y / layouts_unit_per_px);
      break;
    }
  }
  int64_t identifier = reinterpret_cast<int64_t>(&touch);
  touch.get()->SetValue(kIdentifier, identifier);

  auto touch_value = lepus_value(std::move(touch));

  auto touches = lepus::CArray::Create();
  touches.get()->push_back(touch_value);

  dict.get()->SetValue(kTouches, std::move(touches));

  auto changed_touches = lepus::CArray::Create();
  changed_touches.get()->emplace_back(std::move(touch_value));
  dict.get()->SetValue(kChangedTouches, std::move(changed_touches));

  return lepus::Value(std::move(dict));
}

/**
 * get Touch Event Param for multi touch
 * @param params touch events detail, struct is:
 * params = {
 *   ui1 tag: [
 *     [
 *       touch identifier,
 *       client_x,
 *       client_y,
 *       page_x,
 *       page_y,
 *       x,
 *       y,
 *     ],
 *     [
 *       // the same struct as above
 *     ],
 *   ],
 *   ui2 tag: ...
 * }
 */
lepus_value TouchEventHandler::GetTouchEventParam(const base::String &handler,
                                                  const Element *target,
                                                  const Element *current_target,
                                                  const lepus_value &params,
                                                  bool is_js_event,
                                                  int64_t timestamp) const {
  BASE_STATIC_STRING_DECL(kType, "type");
  BASE_STATIC_STRING_DECL(kTarget, "target");
  BASE_STATIC_STRING_DECL(kCurrentTarget, "currentTarget");
  BASE_STATIC_STRING_DECL(kTouches, "touches");
  BASE_STATIC_STRING_DECL(kChangedTouches, "changedTouches");

  // TODO(songshourui.null): use static variable to instead dict's key
  auto dict = lepus::Dictionary::Create();
  dict.get()->SetValue(kType, handler);
  AddTimestampProperty(dict.get(), timestamp);
  dict.get()->SetValue(
      kTarget, GetTargetInfo(target->impl_id(), target->data_model(), target,
                             is_js_event));
  dict.get()->SetValue(
      kCurrentTarget,
      GetTargetInfo(current_target->impl_id(), current_target->data_model(),
                    current_target, is_js_event));
  // keep detail reserved, no parameter passed now.
  auto detail = lepus::Dictionary::Create();
  float detail_x = 0.f, detail_y = 0.f;

  ElementManager *manager = target->element_manager();
  bool enable_multi_touch_params_compatible =
      manager ? manager->GetEnableMultiTouchParamsCompatible() : false;

  // if touch_cancel, current_touches will be cleaned after send_event_function
  // is called, because GetTouchEventParam is called in loop
  if (handler == EVENT_TOUCH_CANCEL) {
    if (enable_multi_touch_params_compatible) {
      dict.get()->SetValue(kChangedTouches,
                           lepus::Value::Clone(current_touches_));
      dict.get()->SetValue(kTouches, lepus::Value::Clone(current_touches_));
    } else {
      dict.get()->SetValue(kChangedTouches,
                           lepus::Value::Clone(current_touches_));
      dict.get()->SetValue(kTouches, lepus::CArray::Create());
    }
    return lepus_value(std::move(dict));
  }

  BASE_STATIC_STRING_DECL(kX, "x");
  BASE_STATIC_STRING_DECL(kY, "y");
  BASE_STATIC_STRING_DECL(kDetail, "detail");
  BASE_STATIC_STRING_DECL(kPageX, "pageX");
  BASE_STATIC_STRING_DECL(kPageY, "pageY");
  BASE_STATIC_STRING_DECL(kClientX, "clientX");
  BASE_STATIC_STRING_DECL(kClientY, "clientY");
  BASE_STATIC_STRING_DECL(kIdentifier, "identifier");

  // store touches in params
  auto changed_touches = lepus::CArray::Create();
  auto touches_with_deleted = lepus::Value::Clone(current_touches_);
  const float layouts_unit_per_px =
      current_target->element_manager()->GetLynxEnvConfig().LayoutsUnitPerPx();
  for (const auto &ui_events : *(params.Table())) {
    // ui_events: {ui tag, ui events}
    if (ui_events.second.IsArray()) {
      // events: including all touches that target is the same ui.
      auto events = ui_events.second.Array();
      for (size_t i = 0; i < events->size(); ++i) {
        // get event info
        const auto &event_info = events->get(i).Array();

        int64_t identifier = static_cast<int64_t>(event_info->get(0).Number());
        float client_x = event_info->get(1).Number();
        float client_y = event_info->get(2).Number();
        float page_x = event_info->get(3).Number();
        float page_y = event_info->get(4).Number();
        float x = event_info->get(5).Number();
        float y = event_info->get(6).Number();

        if (identifier == 0) {
          detail_x = page_x / layouts_unit_per_px;
          detail_y = page_y / layouts_unit_per_px;
        }

        auto touch = lepus::Dictionary::Create();
        touch->SetValue(kPageX, page_x / layouts_unit_per_px);
        touch->SetValue(kPageY, page_y / layouts_unit_per_px);
        touch->SetValue(kClientX, client_x / layouts_unit_per_px);
        touch->SetValue(kClientY, client_y / layouts_unit_per_px);
        touch->SetValue(kX, x / layouts_unit_per_px);
        touch->SetValue(kY, y / layouts_unit_per_px);
        touch->SetValue(kIdentifier, identifier);

        auto touch_value = lepus_value(std::move(touch));
        changed_touches->push_back(touch_value);

        // find whether this touch identifier is in current_touches_. If it
        // doesn't ui_in_current_touches, then insert it, or modify or delete it
        bool ui_in_current_touches = false;
        auto touches = current_touches_.Array();
        for (size_t j = 0; j < touches->size(); ++j) {
          if (touches->get(j).Table()->GetValue(kIdentifier).Number() ==
              identifier) {
            ui_in_current_touches = true;
            if (handler == EVENT_TOUCH_END && need_erase_touches_) {
              touches->Erase(static_cast<uint32_t>(j));
              break;
            }
            touches->set(j, touch_value);
            break;
          }
        }
        // current_touches don't include touch, add it into current_touches_
        if (handler == EVENT_TOUCH_START && !ui_in_current_touches) {
          touches->emplace_back(std::move(touch_value));
        }
      }
    }
  }
  detail.get()->SetValue(kX, detail_x);
  detail.get()->SetValue(kY, detail_y);
  dict.get()->SetValue(kDetail, std::move(detail));
  dict.get()->SetValue(kChangedTouches, std::move(changed_touches));
  // if not using clone, in further process, current_touches_ will be turned to
  // readonly.
  if (enable_multi_touch_params_compatible && handler == EVENT_TOUCH_END) {
    dict.get()->SetValue(kTouches, std::move(touches_with_deleted));
  } else {
    dict.get()->SetValue(kTouches, lepus::Value::Clone(current_touches_));
  }
  return lepus_value(std::move(dict));
}

lepus::Value TouchEventHandler::GetTargetInfo(int32_t impl_id,
                                              const AttributeHolder *holder,
                                              const Element *element,
                                              bool is_js_event) {
  auto dict = lepus::Dictionary::Create();
  if (holder != nullptr) {
    BASE_STATIC_STRING_DECL(kId, "id");
    BASE_STATIC_STRING_DECL(kDataset, "dataset");
    BASE_STATIC_STRING_DECL(kUid, "uid");
    BASE_STATIC_STRING_DECL(kNodeIndex, "nodeIndex");

    dict.get()->SetValue(kId, holder->idSelector());
    auto data_set = lepus::Dictionary::Create();
    for (const auto &[key, value] : holder->dataset()) {
      data_set.get()->SetValue(key, value);
    }
    dict.get()->SetValue(kDataset, std::move(data_set));
    dict.get()->SetValue(kUid, impl_id);
    ElementManager *manager = element ? element->element_manager() : nullptr;
    if (manager && manager->GetEnableEventTargetInfoNodeIndex()) {
      dict.get()->SetValue(kNodeIndex, element->NodeIndex());
    }
  }

  // element ref needed in element worklet
  if (element != nullptr && !is_js_event) {
    BASE_STATIC_STRING_DECL(kElementRefptr, "elementRefptr");
    dict.get()->SetValue(kElementRefptr,
                         fml::RefPtr<Element>(const_cast<Element *>(element)));
  }

  return lepus::Value(std::move(dict));
}

lepus::Value TouchEventHandler::GetCustomEventParam(
    const std::string &name, const std::string &pname,
    const EventOption &option, Element *target, Element *current_target,
    const lepus::Value &data, bool is_js_event) const {
  BASE_STATIC_STRING_DECL(kType, "type");
  BASE_STATIC_STRING_DECL(kTarget, "target");
  BASE_STATIC_STRING_DECL(kCurrentTarget, "currentTarget");
  BASE_STATIC_STRING_DECL(kId, "id");
  BASE_STATIC_STRING_DECL(kDataset, "dataset");
  BASE_STATIC_STRING_DECL(kTimestamp, "timestamp");
  BASE_STATIC_STRING_DECL(kParams, "params");
  base::String pname_str(pname);

  auto dict = lepus::Dictionary::Create();
  lepus::Value para(dict);
  dict.get()->SetValue(kType, name);
  int64_t timestamp = 0;
  if (data.IsTable() && data.Table().get()->Contains(kTimestamp)) {
    timestamp = data.Table().get()->GetValue(kTimestamp).Number();
    data.Table().get()->Erase(kTimestamp);
  }
  AddTimestampProperty(dict.get(), timestamp);
  lepus::Value current_target_dict;
  if (current_target) {
    current_target_dict =
        GetTargetInfo(current_target->impl_id(), current_target->data_model(),
                      current_target, is_js_event);
  } else {
    LOGE("GetCustomEventParam error: the current_target is null.");
    current_target_dict = lepus::Value(lepus::Dictionary::Create());
  }
  lepus::Value target_dict;
  if (target) {
    target_dict = GetTargetInfo(target->impl_id(), target->data_model(), target,
                                is_js_event);
  } else {
    LOGE("GetCustomEventParam error: the target is null.");
    target_dict = lepus::Value(lepus::Dictionary::Create());
  }
  // CustomEvent should contain type, timestamp, target, currentTarget and
  // detail. In the previous version (<= 2.0), Native CustomEvent contains
  // target.id, target.dataset, target.para. To avoid beak change, when
  // engineVersion <= 2.0, add target.id, target.dataset & target.para to
  // dict.
  if (base::Version(version_) < base::Version(LYNX_VERSION_2_1) &&
      !option.from_frontend_) {
    current_target_dict.Table()->SetValue(pname_str, data);
    target_dict.Table()->SetValue(pname_str, data);
    dict.get()->SetValue(kId, target_dict.Table()->GetValue(kId));
    dict.get()->SetValue(kDataset, target_dict.Table()->GetValue(kDataset));
    report::FeatureCounter::Instance()->Count(
        report::LynxFeature::CPP_UI_CUSTOM_EVENT_PARAMETER_BUG);
  }
  dict.get()->SetValue(kCurrentTarget, current_target_dict);
  dict.get()->SetValue(kTarget, target_dict);
  dict.get()->SetValue(pname_str, data);
  if (pname_str.IsEqual(kParams) && !option.from_frontend_) {
    BASE_STATIC_STRING_DECL(kDetail, "detail");
    dict.get()->SetValue(kDetail, data);
  }
  // CustomEvent should contain type, timestamp, target, currentTarget and
  // detail. In the previous version (<= 1.5), FeCustomEvent is actually
  // FeCustomEvent.detail. To avoid beak change, when engineVersion < 1.6,
  // use data's key/value pair override the CustomEvent.
  if (base::Version(version_) < base::Version(LYNX_VERSION_1_6) &&
      option.from_frontend_) {
    if (data.IsObject()) {
      ForEachLepusValue(
          data, [&dict](const lepus::Value &key, const lepus::Value &value) {
            dict->SetValue(key.String(), value);
          });
    } else {
      para = data;
    }
    report::FeatureCounter::Instance()->Count(
        report::LynxFeature::CPP_FE_CUSTOM_EVENT_PARAMETER_BUG);
  }
  return para;
}

bool TouchEventHandler::HandleEventInternal(
    const ResponseChainVector &response_chain, const std::string &event_name,
    const EventOption &option, EventOpsVector &operation) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_HANDLE_EVENT_INTERNAL, "name",
              event_name);
  if (response_chain.empty()) {
    LOGI(
        "Lynx HandleEventInternal failed, response_chain empty & event_name "
        "is" +
        event_name);
    return false;
  }

  Element *target = *response_chain.begin();
  if (!option.lepus_event_) {
    for (const auto &current_target : response_chain) {
      if (current_target && current_target->EnableTriggerGlobalEvent()) {
        operation.emplace_back(nullptr, target, current_target, true);
      }
    }
  }

  base::String base_str_name(event_name);

  ElementManager *manager = target->element_manager();
  if (manager->GetGlobalBindElementIds(base_str_name).size() > 0) {
    for (const auto &id : manager->GetGlobalBindElementIds(base_str_name)) {
      Element *cur_target = node_manager_->Get(id);
      if (cur_target == nullptr) {
        LOGI(
            "TouchEventHandler::HandleEventInternal global bind current target "
            "is null, id is "
            << id);
        continue;
      }

      if (cur_target->IsDetached()) {
        LOGI(
            "TouchEventHandler::HandleEventInternal global bind current target "
            "is detached, id is "
            << id);
        continue;
      }

      const auto &set = cur_target->GlobalBindTarget();
      if (!set.has_value() || set->empty()) {
        // if set is empty, means the target is all other elements
        operation.append(
            std::move(TouchEventHandler::push_global_bind_operation_f_(
                base_str_name, cur_target, target)));
      } else {
        if (option.bubbles_) {
          for (const auto &target : response_chain) {
            operation.append(
                std::move(TouchEventHandler::get_global_bind_operations_f_(
                    base_str_name, cur_target, target, *set)));
          }
        } else {
          operation.append(
              std::move(TouchEventHandler::get_global_bind_operations_f_(
                  base_str_name, cur_target, target, *set)));
        }
      }
    }
  }

  bool consume = false;
  bool capture = false;
  if (option.capture_phase_) {
    Element *cur_target = nullptr;
    for (auto iter = response_chain.rbegin(); iter != response_chain.rend();
         ++iter) {
      cur_target = *iter;
      if (cur_target == nullptr) break;
      auto handlers =
          TouchEventHandler::get_handlers_f_(cur_target, base_str_name, false);
      bool need_break = false;
      for (auto handler : handlers) {
        // Need to copy rather than ref because the handler may be a null
        // pointer
        if (!handler) {
          continue;
        }
        if (handler->IsCaptureCatchEvent()) {
          operation.emplace_back(handler, target, cur_target, false);
          capture = true;
          consume = true;
          // Set need_break to true to exit the outer loop
          need_break = true;
        } else if (handler->IsCaptureBindEvent()) {
          operation.emplace_back(handler, target, cur_target, false);
          consume = true;
        }
      }
      if (need_break) {
        // Exit the outer loop if need_break is true
        break;
      }
    }
  }

  if (!capture) {
    for (auto *cur_target : response_chain) {
      if (cur_target == nullptr) break;
      auto handlers =
          TouchEventHandler::get_handlers_f_(cur_target, base_str_name, false);
      bool need_break = false;
      for (auto handler : handlers) {
        // Need to copy rather than ref because the handler may be a null
        // pointer
        if (!handler) continue;
        if (handler->IsCatchEvent()) {
          operation.emplace_back(handler, target, cur_target, false);
          consume = true;
          // Set need_break to true to exit the outer loop
          need_break = true;
        } else if (handler->IsBindEvent()) {
          operation.emplace_back(handler, target, cur_target, false);
          consume = true;
          if (!option.bubbles_) {
            if (option.from_frontend_ && cur_target != response_chain.front()) {
              report::FeatureCounter::Instance()->Count(
                  report::LynxFeature::CPP_FE_CUSTOM_EVENT_BUBBLE_BUG);
            }
            // Set need_break to true to exit the outer loop
            need_break = true;
          }
        }
      }
      if (need_break) {
        // Exit the outer loop if need_break is true
        break;
      }
    }  // for
  }    // if
  return consume;
}

std::string TouchEventHandler::GetEventType(const EventType &type) const {
  std::string str;
  switch (type) {
    case EventType::kTouch:
      str = "TouchEvent";
      break;
    case EventType::kCustom:
      str = "CustomEvent";
      break;
    case EventType::kComponent:
      str = "ComponentEvent";
      break;
    case EventType::kBubble:
      str = "BubbleEvent";
      break;
    default:
      str = "UnknownEvent";
      break;
  }
  return str;
}

void TouchEventHandler::SendPageEvent(const EventType &type,
                                      const std::string &page_name,
                                      const std::string &event_name,
                                      const std::string &handler,
                                      const lepus::Value &info,
                                      uint64_t trace_flow_id) const {
  LOGI("SendPageEvent " << GetEventType(type) << ": " << event_name
                        << " with function: " << handler);
  auto args = lepus::CArray::Create();
  args->emplace_back(page_name);
  args->emplace_back(handler);
  // info be ShallowCopy first to avoid to be marked const.
  args->emplace_back(lepus_value::ShallowCopy(info));
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypeSendPageEvent,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(lepus::Value(std::move(args))));
  event->SetTraceFlowId(trace_flow_id);
  context_proxy_delegate_.DispatchMessageEvent(std::move(event));
  if (type != EventType::kComponent) {
    constexpr const static char *kPrefix = "Page";
    tasm::replay::ReplayController::SendFileByAgent(
        kPrefix + GetEventType(type),
        tasm::replay::ReplayController::ConvertEventInfo(info));
  }
}

void TouchEventHandler::PublishComponentEvent(const EventType &type,
                                              const std::string &component_id,
                                              const std::string &event_name,
                                              const std::string &handler,
                                              const lepus::Value &info,
                                              uint64_t trace_flow_id) const {
  LOGI("PublishComponentEvent " << GetEventType(type) << ": " << event_name
                                << " with function: " << handler);

  auto args = lepus::CArray::Create();
  args->emplace_back(component_id);
  args->emplace_back(handler);
  // info be ShallowCopy first to avoid to be marked const.
  args->emplace_back(lepus_value::ShallowCopy(info));
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypePublishComponentEvent,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(lepus::Value(std::move(args))));
  event->SetTraceFlowId(trace_flow_id);
  context_proxy_delegate_.DispatchMessageEvent(std::move(event));
  if (type != EventType::kComponent) {
    constexpr const static char *kPrefix = "Component";
    tasm::replay::ReplayController::SendFileByAgent(
        kPrefix + GetEventType(type),
        tasm::replay::ReplayController::ConvertEventInfo(info));
  }
}

void TouchEventHandler::SendGlobalEvent(TemplateAssembler *tasm,
                                        const EventType &type,
                                        const std::string &name,
                                        const lepus::Value &info) const {
  LOGI("SendGlobalEvent " << GetEventType(type) << ": " << name);
  auto args = lepus::CArray::Create();
  args->emplace_back(name);
  // info be ShallowCopy first to avoid to be marked const.
  args->emplace_back(lepus_value::ShallowCopy(info));
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypeSendGlobalEvent,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(lepus::Value(std::move(args))));
  context_proxy_delegate_.DispatchMessageEvent(std::move(event));

  auto *native_context_proxy =
      tasm != nullptr
          ? tasm->GetContextProxy(runtime::ContextProxy::Type::kNative)
          : nullptr;
  if (native_context_proxy != nullptr &&
      native_context_proxy->HasEventListener(
          runtime::kMessageEventTypeGlobalEvent)) {
    auto native_context_args = lepus::CArray::Create();
    native_context_args->emplace_back(name);
    auto native_context_params = lepus::CArray::Create();
    native_context_params->emplace_back(lepus_value::ShallowCopy(info));
    native_context_args->emplace_back(std::move(native_context_params));
    auto native_context_event = fml::MakeRefCounted<runtime::MessageEvent>(
        runtime::kMessageEventTypeGlobalEvent,
        runtime::ContextProxy::Type::kNative,
        runtime::ContextProxy::Type::kCoreContext,
        std::make_unique<pub::ValueImplLepus>(
            lepus::Value(std::move(native_context_args))));
    native_context_proxy->DispatchEvent(std::move(native_context_event));
  }

  if (type != EventType::kComponent) {
    constexpr const static char *kPrefix = "Global";
    tasm::replay::ReplayController::SendFileByAgent(
        kPrefix + GetEventType(type),
        tasm::replay::ReplayController::ConvertEventInfo(info));
  }
}

void TouchEventHandler::TriggerLepusBridgesAsync(
    const EventType &type, TemplateAssembler *tasm,
    const std::string &event_name,
    const std::vector<PiperEventContent> &piper_event_vec) const {
  for (auto &event : piper_event_vec) {
    const auto &func_name = event.piper_func_name_.str();
    auto func_args = event.piper_func_args_;
    LOGI("TriggerPiperEventAsync " << GetEventType(type) << ": " << event_name
                                   << " with function: " << func_name);

    tasm->TriggerLepusBridgeAsync(func_name, func_args);
    if (type != EventType::kComponent) {
      constexpr const static char *kPrefix = "Bridge";
      tasm::replay::ReplayController::SendFileByAgent(
          kPrefix + GetEventType(type),
          tasm::replay::ReplayController::ConvertEventInfo(func_args));
    }
  }
}

void TouchEventHandler::EnsureGestureManager(runtime::MTSRuntime *context) {
  // Ensure that the context is valid and the gesture_manager_ is empty
  if (context && gesture_manager_.IsEmpty()) {
    // Create a new object for gesture_manager_ using the provided context
    gesture_manager_ = Utils::CreateGestureManager(context);
  }
}

// This method is used to call the front-end framework layer entry function in
// Fiber scenarios.
std::optional<lepus::Value> TouchEventHandler::TriggerFiberElementWorklet(
    tasm::TemplateAssembler *tasm, const lepus::Value &worklet_info,
    const lepus::Value &event_param, int element_id, tasm::EventType type,
    runtime::MTSRuntime *context) const {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TOUCH_EVENT_TRIGGER_FIBER_ELEMENT_WORKLET);

  if (tasm == nullptr) {
    LOGE(
        "TouchEventHandler::TriggerFiberElementWorklet failed since tasm "
        "is null.");
    return std::nullopt;
  }

  if (worklet_info.IsEmpty()) {
    LOGE(
        "TouchEventHandler::TriggerFiberElementWorklet failed since "
        "worklet_info is empty "
        "is null.");
    return std::nullopt;
  }

  if (context == nullptr) {
    LOGE(
        "TouchEventHandler::TriggerFiberElementWorklet failed since "
        "QuickContext "
        "is null.");
    return std::nullopt;
  }

  constexpr const static char kEntryFunction[] = "runWorklet";
  BASE_STATIC_STRING_DECL(kRunWorkletSource, "source");

  // Get the worklet function value
  const auto worklet_function_value =
      context->GetGlobalData(BASE_STATIC_STRING(kEntryFunction));
  auto param_array = lepus::CArray::Create();
  param_array->push_back(event_param);

  auto options = lepus::Dictionary::Create();

  if (!gesture_manager_.IsEmpty() && type == tasm::EventType::kGesture) {
    param_array->push_back(gesture_manager_);
    options.get()->SetValue(kRunWorkletSource,
                            static_cast<int>(tasm::RunWorkletType::kGesture));
  } else {
    options.get()->SetValue(kRunWorkletSource,
                            static_cast<int>(tasm::RunWorkletType::kEvents));
  }

  // Call the worklet function with closure
  lepus::Value call_result_value = context->CallClosure(
      worklet_function_value, worklet_info,
      lepus::Value(std::move(param_array)), lepus::Value(std::move(options)));

  return call_result_value;
}

EventResult TouchEventHandler::FireElementWorklet(
    EventContext &context, const std::string &component_id,
    const std::string &entry_name, tasm::TemplateAssembler *tasm,
    EventHandler *handler, const lepus::Value &value, int element_id) const {
  std::shared_ptr<PipelineOptions> current_option =
      std::make_shared<PipelineOptions>();
  tasm::PipelineScope pipeline_scope(tasm, current_option);

  EventResult result = EventResult::kDefault;
  if (tasm && tasm->EnableFiberArch()) {
    // trigger worklet in fiber
    LOGI("Fire Fiber Element Worklet " << GetEventType(context.event_type)
                                       << ": " << context.event_name);
    auto call_result_value = TriggerFiberElementWorklet(
        tasm, handler->lepus_object(), value, element_id, context.event_type,
        handler->lepus_context());

    BASE_STATIC_STRING_DECL(kEventResult, "eventReturnResult");
    if (call_result_value.has_value() && call_result_value->IsObject()) {
      result = static_cast<EventResult>(
          call_result_value->GetProperty(kEventResult).Number());
    }
  } else {
#if ENABLE_LEPUSNG_WORKLET
    LOGI("FireLepusEvent " << GetEventType(context.event_type) << ": "
                           << context.event_name);
    result = lynx::worklet::LepusElement::FireElementWorklet(
        component_id, entry_name, tasm, handler->lepus_function(),
        handler->lepus_script(), value, task_handler_, element_id,
        context.event_type);
    // trigger patch finish when a worklet operation is completed
    tasm->page_proxy()->element_manager()->SetNeedsLayout();
    tasm->page_proxy()->element_manager()->RequestResolve(current_option);
#endif  // ENABLE_LEPUSNG_WORKLET
  }
  if (context.event_type != EventType::kComponent) {
    constexpr const static char *kPrefix = "Lepus";
    tasm::replay::ReplayController::SendFileByAgent(
        kPrefix + GetEventType(context.event_type),
        tasm::replay::ReplayController::ConvertEventInfo(value));
  }
  return result;
}

void TouchEventHandler::StartEventGenerate(TemplateAssembler *tasm,
                                           const std::string &page_name,
                                           const lepus::Value &event_params) {
  if (!event_params.IsArrayOrJSArray() || event_params.GetLength() < 6) {
    return;
  }
  const std::string &event_name = event_params.GetProperty(0).StdString();
  EventType event_type =
      static_cast<EventType>(event_params.GetProperty(1).Number());
  int32_t target_sign = event_params.GetProperty(2).Number();
  int64_t event_timestamp = event_params.GetProperty(3).Number();
  int64_t event_id = event_params.GetProperty(4).Number();
  const lepus::Value &event_detail = event_params.GetProperty(5);

  LOGI("TouchEventHandler::StartEventGenerate "
       << tasm << " " << event_id << " " << event_name << " " << target_sign)

  if (event_type == EventType::kTouch) {
    if (!event_detail.IsArrayOrJSArray()) {
      return;
    }
    bool is_multi_finger = event_detail.GetProperty(0).Bool();
    lepus::Value ui_touch_map;
    float client_x = 0, client_y = 0, page_x = 0, page_y = 0, view_x = 0,
          view_y = 0;
    event::TouchEventTargetPoints current_target_points;
    if (is_multi_finger) {
      if (event_detail.GetLength() >= 2) {
        ui_touch_map = event_detail.GetProperty(1);
      }
    } else {
      if (event_detail.GetLength() >= 7) {
        client_x = event_detail.GetProperty(1).Number();
        client_y = event_detail.GetProperty(2).Number();
        page_x = event_detail.GetProperty(3).Number();
        page_y = event_detail.GetProperty(4).Number();
        view_x = event_detail.GetProperty(5).Number();
        view_y = event_detail.GetProperty(6).Number();
      }
      if (event_detail.GetLength() >= 8) {
        current_target_points =
            ParseCurrentTargetPoints(event_detail.GetProperty(7));
      }
    }

    std::shared_ptr<EventInfo> event_info;
    if (is_multi_finger) {
      event_info = std::make_shared<EventInfo>(ui_touch_map, event_timestamp);
    } else {
      event_info = std::make_shared<EventInfo>(
          target_sign, view_x, view_y, client_x, client_y, page_x, page_y,
          event_timestamp, std::move(current_target_points));
    }

    EventContext event_context = {
        .event_type = event_type,
        .event_name = event_name,
        .page_name = page_name,
        .option = {.bubbles_ = true,
                   .composed_ = true,
                   .capture_phase_ = true,
                   .lepus_event_ = false,
                   .from_frontend_ = false},
        .get_event_params =
            [this, event_name, event_info](
                Element *target, Element *current_target, bool is_js_event) {
              return GetTouchEventParam(event_name, target, current_target,
                                        *event_info, is_js_event);
            },
        .target_sign = target_sign,
        .event_timestamp = event_timestamp,
        .event_id = event_id};

    auto queue_response_chain = [&](int32_t sign) {
      const auto event_chain = GenerateResponseChain(
          tasm ? tasm->page_proxy() : nullptr, sign, event_context.option);
      QueuedResponseChain queued_chain;
      queued_chain.reserve(event_chain.size());
      for (auto *element : event_chain) {
        queued_chain.emplace_back(element->WeakFromThis());
      }
      event_context.event_chain_map.insert_or_assign(sign,
                                                     std::move(queued_chain));
    };
    if (is_multi_finger) {
      for (auto &event : *event_info->params.Table()) {
        queue_response_chain(std::stoi(event.first.str()));
      }
    } else {
      queue_response_chain(target_sign);
    }
    event_queue_.insert_or_assign(event_id, std::move(event_context));
  }

  HandleGlobalBindAndTriggerEvent(tasm, event_id);
}

void TouchEventHandler::HandleGlobalBindAndTriggerEvent(TemplateAssembler *tasm,
                                                        int64_t event_id) {
  const auto &item = event_queue_.find(event_id);
  if (item == event_queue_.end()) {
    LOGI("TouchEventHandler::HandleGlobalBindAndTriggerEvent not find"
         << tasm << " " << event_id)
    return;
  }

  EventContext &event_context = item->second;
  for (const auto &pair : event_context.event_chain_map) {
    const std::string &event_name = event_context.event_name;
    const EventOption &event_option = event_context.option;
    int64_t target_sign = pair.first;
    const auto &event_chain = pair.second;
    LOGI("TouchEventHandler::HandleGlobalBindAndTriggerEvent "
         << tasm << " " << event_id << " " << event_name << " " << target_sign
         << " " << event_chain.size())
    if (event_chain.empty()) {
      continue;
    }

    auto *target = GetAttachedElement(event_chain.front());
    if (!target) {
      continue;
    }

    EventOpsVector event_ops;
    if (!event_option.lepus_event_) {
      for (const auto &node : event_chain) {
        auto *current_target = GetAttachedElement(node);
        if (current_target && current_target->EnableTriggerGlobalEvent()) {
          event_ops.emplace_back(nullptr, target, current_target, true);
        }
      }
    }

    ElementManager *manager = target->element_manager();
    if (manager->GetGlobalBindElementIds(event_name).size() > 0) {
      for (const auto &id : manager->GetGlobalBindElementIds(event_name)) {
        Element *cur_target = node_manager_->Get(id);
        if (!cur_target || cur_target->IsDetached()) {
          continue;
        }
        const auto &set = cur_target->GlobalBindTarget();
        if (!set.has_value() || set->empty()) {
          // if set is empty, means the target is all other elements
          event_ops.append(
              std::move(TouchEventHandler::push_global_bind_operation_f_(
                  event_name, cur_target, target)));
        } else {
          if (event_option.bubbles_) {
            for (const auto &node : event_chain) {
              if (auto *path_target = GetAttachedElement(node)) {
                event_ops.append(
                    TouchEventHandler::get_global_bind_operations_f_(
                        event_name, cur_target, path_target, *set));
              }
            }
          } else {
            event_ops.append(
                std::move(TouchEventHandler::get_global_bind_operations_f_(
                    event_name, cur_target, target, *set)));
          }
        }
      }
    }
    auto &queued_ops = event_context.event_ops_map[target_sign];
    queued_ops.reserve(event_ops.size());
    for (const auto &operation : event_ops) {
      queued_ops.emplace_back(operation);
    }
  }

  StartEventFire(tasm, false, event_id, false);
}

void TouchEventHandler::StartEventCapture(TemplateAssembler *tasm,
                                          int64_t event_id) {
  const auto &item = event_queue_.find(event_id);
  if (item == event_queue_.end()) {
    LOGI("TouchEventHandler::StartEventCapture not find" << tasm << " "
                                                         << event_id)
    return;
  }

  EventContext &event_context = item->second;
  const std::string &event_name = event_context.event_name;
  const EventOption &event_option = event_context.option;
  base::InlineVector<std::pair<int64_t, bool>, 2> target_catch_vec;
  for (const auto &pair : event_context.event_chain_map) {
    int64_t target_sign = pair.first;
    const auto &event_chain = pair.second;
    LOGI("TouchEventHandler::StartEventCapture "
         << tasm << " " << event_id << " " << event_name << " " << target_sign
         << " " << event_chain.size())
    if (event_chain.empty()) {
      continue;
    }

    auto *target = GetAttachedElement(event_chain.front());
    if (!target) {
      target_catch_vec.emplace_back(target_sign, false);
      continue;
    }

    auto &event_ops = event_context.event_ops_map[target_sign];
    bool capture = false;
    if (event_option.capture_phase_) {
      for (auto iter = event_chain.rbegin(); iter != event_chain.rend();
           ++iter) {
        auto *cur_target = GetAttachedElement(*iter);
        if (!cur_target) {
          continue;
        }

        auto handlers =
            TouchEventHandler::get_handlers_f_(cur_target, event_name, false);
        bool need_break = AppendFiberEventListeners(
            target, cur_target, event_name, true, event_ops);
        capture |= need_break;
        for (auto handler : handlers) {
          // Need to copy rather than ref because the handler may be a null
          // pointer
          if (!handler) {
            continue;
          }
          if (handler->IsCaptureCatchEvent()) {
            event_ops.emplace_back(
                EventOperation(handler, target, cur_target, false));
            capture = true;
            // Set need_break to true to exit the outer loop
            need_break = true;
          } else if (handler->IsCaptureBindEvent()) {
            event_ops.emplace_back(
                EventOperation(handler, target, cur_target, false));
          }
        }
        if (need_break) {
          // Exit the outer loop if need_break is true
          break;
        }
      }
    }
    target_catch_vec.push_back(std::make_pair(target_sign, capture));
  }

  for (const auto &pair : target_catch_vec) {
    tasm->OnEventCapture(pair.first, pair.second, event_id);
  }
}

void TouchEventHandler::StartEventBubble(TemplateAssembler *tasm,
                                         int64_t event_id) {
  const auto &item = event_queue_.find(event_id);
  if (item == event_queue_.end()) {
    LOGI("TouchEventHandler::StartEventBubble not find" << tasm << " "
                                                        << event_id)
    return;
  }

  EventContext &event_context = item->second;
  const std::string &event_name = event_context.event_name;
  const EventOption &event_option = event_context.option;
  base::InlineVector<std::pair<int64_t, bool>, 2> target_catch_vec;
  for (const auto &pair : event_context.event_chain_map) {
    int64_t target_sign = pair.first;
    const auto &event_chain = pair.second;
    LOGI("TouchEventHandler::StartEventBubble "
         << tasm << " " << event_id << " " << event_name << " " << target_sign
         << " " << event_chain.size())
    if (event_chain.empty()) {
      continue;
    }

    auto *target = GetAttachedElement(event_chain.front());
    if (!target) {
      target_catch_vec.emplace_back(target_sign, false);
      continue;
    }

    auto &event_ops = event_context.event_ops_map[target_sign];
    bool bubble = false;
    if (event_option.bubbles_) {
      for (const auto &node : event_chain) {
        auto *cur_target = GetAttachedElement(node);
        if (!cur_target) {
          continue;
        }

        auto handlers =
            TouchEventHandler::get_handlers_f_(cur_target, event_name, false);
        bool need_break = AppendFiberEventListeners(
            target, cur_target, event_name, false, event_ops);
        bubble |= need_break;
        for (auto handler : handlers) {
          // Need to copy rather than ref because the handler may be a null
          // pointer
          if (!handler) {
            continue;
          }
          if (handler->IsCatchEvent()) {
            event_ops.emplace_back(
                EventOperation(handler, target, cur_target, false));
            bubble = true;
            // Set need_break to true to exit the outer loop
            need_break = true;
          } else if (handler->IsBindEvent()) {
            event_ops.emplace_back(
                EventOperation(handler, target, cur_target, false));
            if (!event_option.bubbles_) {
              // Set need_break to true to exit the outer loop
              need_break = true;
            }
          }
        }
        if (need_break) {
          // Exit the outer loop if need_break is true
          break;
        }
      }
    }
    target_catch_vec.push_back(std::make_pair(target_sign, bubble));
  }

  for (const auto &pair : target_catch_vec) {
    tasm->OnEventBubble(pair.first, pair.second, event_id);
  }
}

void TouchEventHandler::StartEventFire(TemplateAssembler *tasm, bool is_stop,
                                       int64_t event_id, bool is_propagation) {
  LOGI("TouchEventHandler::StartEventFire " << tasm << " " << event_id << " "
                                            << is_stop << " " << is_propagation)
  const auto &item = event_queue_.find(event_id);
  if (item == event_queue_.end()) {
    LOGI("TouchEventHandler::StartEventFire not find" << tasm << " "
                                                      << event_id)
    return;
  }

  auto completed_event = is_propagation ? event_queue_.extract(item)
                                        : decltype(event_queue_)::node_type();
  EventContext &event_context =
      is_propagation ? completed_event.mapped() : item->second;
  const std::string &event_name = event_context.event_name;
  if (!is_stop) {
    for (const auto &pair : event_context.event_ops_map) {
      int64_t target_sign = pair.first;
      const auto &event_ops = pair.second;
      bool stop_immediate_propagation = false;
      const QueuedEventOperation *stop_propagation_op = nullptr;
      fml::RefPtr<event::TouchEvent> listener_event;
      LOGI("TouchEventHandler::StartEventFire "
           << tasm << " " << event_id << " " << event_name << " " << target_sign
           << " " << event_ops.size())

      if (event_name == EVENT_TOUCH_START) {
        long_press_consumed_ = false;
      }
      if (event_name == EVENT_LONG_PRESS &&
          std::any_of(event_ops.begin(), event_ops.end(), [](const auto &op) {
            return op.HasLiveCallback() && GetAttachedElement(op.target) &&
                   GetAttachedElement(op.current_target);
          })) {
        long_press_consumed_ = true;
      }
      if (event_name == EVENT_TAP && long_press_consumed_) {
        continue;
      }

      for (const auto &op : event_ops) {
        auto *target = GetAttachedElement(op.target);
        auto *current_target = GetAttachedElement(op.current_target);
        if (!target || !current_target || !op.HasLiveCallback()) {
          continue;
        }
        fml::RefPtr<Element> target_ref(target);
        fml::RefPtr<Element> current_target_ref(current_target);
        auto *handler = op.handler.get();
        bool is_js_event = !handler || handler->is_js_event();
        const lepus_value &params = event_context.get_event_params(
            target_ref.get(), current_target_ref.get(), is_js_event);
        if (op.global_event) {
          SendGlobalEvent(tasm, event_context.event_type,
                          event_context.event_name, params);
        } else {
          // trigger jsb event
          if (handler && handler->is_piper_event()) {
            const auto piper_events = *handler->piper_event_vec();
            TriggerLepusBridgesAsync(event_context.event_type, tasm,
                                     event_context.event_name, piper_events);
            continue;
          }

          if (stop_immediate_propagation ||
              (stop_propagation_op &&
               (stop_propagation_op->current_target.get() != current_target ||
                stop_propagation_op->phase != op.phase))) {
            is_stop = true;
            continue;
          }

          if (op.listener) {
            if (!listener_event) {
              listener_event = fml::MakeRefCounted<event::TouchEvent>(
                  event_name, 0, 0, 0, 0, 0, 0, event_context.event_timestamp);
              listener_event->set_target(target_ref->GetWeakTarget());
            }
            listener_event->set_current_target(
                current_target_ref->GetWeakTarget());
            listener_event->set_event_phase(
                op.phase == EventPhase::kCAPTURING_PHASE
                    ? event::Event::PhaseType::kCapturingPhase
                    : event::Event::PhaseType::kBubblingPhase);
            listener_event->set_detail(params);
            op.listener->Invoke(listener_event);
            if (listener_event->is_stop_immediate_propagation()) {
              stop_immediate_propagation = true;
              is_stop = true;
            } else if (listener_event->is_stop_propagation()) {
              stop_propagation_op = &op;
              is_stop = true;
            }
            continue;
          }

          if (!is_js_event && use_lepus_ng_) {
            EventHandler dispatch_handler(*handler);
            EventResult result = FireElementWorklet(
                event_context, current_target_ref->ParentComponentIdString(),
                current_target_ref->ParentComponentEntryName(), tasm,
                &dispatch_handler, params, current_target_ref->impl_id());
            if (static_cast<int>(result) &
                static_cast<int>(EventResult::kStopImmediatePropagationBit)) {
              // If stopImmediatePropagation() is invoked during one such call,
              // no remaining listeners will be called, either on that element
              // or any other element.
              stop_immediate_propagation = true;
            } else if (static_cast<int>(result) &
                       static_cast<int>(EventResult::kStopPropagationBit)) {
              // stopPropagation() prevents further propagation of the current
              // event in the capturing and bubbling phases. stop_propagation_op
              // = &op;
              stop_propagation_op = &op;
            }
            continue;
          }

          // Since EmbeddedMode depends on AirMode, FireEvent will be
          // intercepted in the case of EmbeddedMode+Frame. Therefore, the
          // AirMode check is removed here to ensure that FireEvent executes
          // normally. StartEventGenerate, StartEventCapture, StartEventBubble,
          // and StartEventFire will be adapted later to follow the new event
          // logic.
          FireEvent(event_context.event_type, event_context.page_name, handler,
                    target_ref.get(), current_target_ref.get(), params);
        }
      }
      if (is_propagation) {
        tasm->OnEventFire(target_sign, is_stop, event_id);
      }
    }
    if (event_name == EVENT_TOUCH_CANCEL) {
      current_touches_ = lepus_value(lepus::CArray::Create());
    }
  }
}

FindEventHandler TouchEventHandler::find_event_f_ =
    [](const EventMap &event_map,
       const base::String &event_name) -> EventHandler * {
  auto it = event_map.find(event_name);
  if (it == event_map.end()) {
    return nullptr;
  }
  return (it->second).get();
};

lepus::Value TouchEventHandler::StopPropagation(runtime::MTSRuntime *ctx,
                                                lepus::Value *argv, int argc,
                                                lepus::Value &eventObj,
                                                EventResult &magic) {
  // StopPropagation is used to stop the event propagation in the current
  // event handler.
  DCHECK(eventObj.IsTable());
  return lepus::Value();
}

GetEventHandlers TouchEventHandler::get_handlers_f_ =
    [](Element *cur_target, const base::String &event_name,
       bool global_bind_event) -> base::InlineVector<EventHandler *, 4> {
  base::InlineVector<EventHandler *, 4> res;
  if (global_bind_event) {
    // Find the event handler in the global bind event map
    auto *global_event_handler = TouchEventHandler::find_event_f_(
        cur_target->global_bind_event_map(), event_name);
    if (global_event_handler) {
      res.push_back(global_event_handler);
    }
  } else {
    // Lepus Event Handler must be in the prior position of JS Event Handler, to
    // make sure When lepusEventHandler calls `stopImmediatePropagation`, JS
    // Event Handler will not be called

    // Find the event handler in the lepus event map
    auto *lepus_event_handler = TouchEventHandler::find_event_f_(
        cur_target->lepus_event_map(), event_name);
    if (lepus_event_handler) {
      res.push_back(lepus_event_handler);
    }
    // Find the event handler in the event map
    auto *js_event_handler =
        TouchEventHandler::find_event_f_(cur_target->event_map(), event_name);
    if (js_event_handler) {
      res.push_back(js_event_handler);
    }
  }
  return res;
};

PushGlobalBindOperation TouchEventHandler::push_global_bind_operation_f_ =
    [](const base::String &event_name, Element *cur_target,
       Element *target) -> EventOpsVector {
  auto handlers =
      TouchEventHandler::get_handlers_f_(cur_target, event_name, true);
  EventOpsVector res;
  for (auto handler : handlers) {
    // Need to copy rather than ref because the handler may be a null
    // pointer
    if (handler != nullptr) {
      res.emplace_back(handler, target, cur_target, false);
    }
  }
  return res;
};

GetGlobalBindOperations TouchEventHandler::get_global_bind_operations_f_ =
    [](const base::String &event_name, Element *cur_target, Element *target,
       const base::LinearFlatSet<std::string> &global_bind_targets)
    -> EventOpsVector {
  EventOpsVector res;
  for (const auto &id_selector : global_bind_targets) {
    // if set not empty, means the target should have not empty id,
    // when data_model is null pointer or element id is empty, then not
    // send event
    if (target->data_model() == nullptr ||
        target->data_model()->idSelector().empty()) {
      continue;
    }
    if (id_selector == target->data_model()->idSelector().str()) {
      res.append(std::move(TouchEventHandler::push_global_bind_operation_f_(
          event_name, cur_target, target)));
    }
  }
  return res;
};

}  // namespace tasm
}  // namespace lynx
