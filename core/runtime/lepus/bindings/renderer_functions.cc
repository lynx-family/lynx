// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepus/bindings/renderer_functions.h"

#include <assert.h>

#include <cmath>
#include <cstdlib>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/include/debug/lynx_assert.h"
#include "base/include/log/logging.h"
#include "base/include/string/string_number_convert.h"
#include "base/include/string/string_utils.h"
#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "base/trace/native/trace_event.h"
#include "build/build_config.h"
#include "core/animation/animation_trace_event_def.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/event/event_dispatcher.h"
#include "core/public/common_constants.h"
#include "core/renderer/css/css_style_sheet_manager.h"
#include "core/renderer/css/css_utils.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_layout_coordinates.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/block_element.h"
#include "core/renderer/dom/fiber/compose_element_handle.h"
#include "core/renderer/dom/fiber/compose_modifier_applicator.h"
#include "core/renderer/dom/fiber/element_template_instance.h"
#include "core/renderer/dom/fiber/element_utils.h"
#include "core/renderer/dom/fiber/for_element.h"
#include "core/renderer/dom/fiber/frame_element.h"
#include "core/renderer/dom/fiber/if_element.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/list_element.h"
#include "core/renderer/dom/fiber/list_element_template_instance.h"
#include "core/renderer/dom/fiber/modifier_element.h"
#include "core/renderer/dom/fiber/none_element.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/platform_types.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/fiber/scroll_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/tree_resolver.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fiber/wrapper_element.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/list_component_info.h"
#include "core/renderer/dom/selector/fiber_element_selector.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/dom/vdom/radon/radon_diff_list_node.h"
#include "core/renderer/dom/vdom/radon/radon_diff_list_node2.h"
#include "core/renderer/dom/vdom/radon/radon_factory.h"
#include "core/renderer/dom/vdom/radon/radon_lazy_component.h"
#include "core/renderer/dom/vdom/radon/radon_list_base.h"
#include "core/renderer/dom/vdom/radon/radon_node.h"
#include "core/renderer/dom/vdom/radon/radon_page.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/renderer/events/events.h"
#include "core/renderer/events/gesture.h"
#include "core/renderer/events/touch_event_handler.h"
#include "core/renderer/pipeline/pipeline_scope.h"
#include "core/renderer/signal/computation.h"
#include "core/renderer/signal/lynx_signal.h"
#include "core/renderer/signal/memo.h"
#include "core/renderer/signal/scope.h"
#include "core/renderer/simple_styling/simple_style_node.h"
#include "core/renderer/simple_styling/style_object.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/renderer/utils/base/tasm_utils.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/renderer/utils/value_utils.h"
#include "core/resource/lazy_bundle/lazy_bundle_utils.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/runtime/common/bindings/event/runtime_constants.h"
#include "core/runtime/common/bindings/resource/response_promise.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/bindings/event/lepus_event_listener.h"
#include "core/runtime/lepus/bindings/modules/lynx_lepus_module.h"
#include "core/runtime/lepus/bindings/renderer.h"
#include "core/runtime/lepus/bindings/resource/response_handler_in_lepus.h"
#include "core/runtime/lepus/bindings/style/shared_css_fragment_wrapper.h"
#include "core/runtime/lepus/builtin.h"
#include "core/runtime/lepus/tasks/lepus_callback_manager.h"
#include "core/runtime/lepus/tasks/lepus_raf_manager.h"
#include "core/runtime/trace/runtime_trace_event_def.h"
#include "core/services/feature_count/feature_counter.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/services/timing_handler/timing_constants_deprecated.h"
#include "core/shared_data/white_board_delegate.h"
#include "core/template_bundle/lynxml/lynxml_style_parser.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_base_css_reader.h"
#include "core/template_bundle/template_codec/binary_decoder/template_binary_reader.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "third_party/modp_b64/modp_b64.h"

#if ENABLE_LEPUSNG_WORKLET
#include "core/renderer/worklet/lepus_element.h"
#include "core/renderer/worklet/lepus_raf_handler.h"
#endif  // ENABLE_LEPUSNG_WORKLET

#if defined(OS_WIN)
#ifdef SetProp
#undef SetProp
#endif  // SetProp
#endif  // OS_WIN

namespace lynx {
namespace tasm {

namespace {

template <class... Args>
lepus::Value RenderFatal(runtime::MTSRuntime* ctx, const char* fmt,
                         Args&&... a) {
  auto err_msg =
      std::string("\nerror code: ")
          .append(std::to_string(error::E_MTS_RENDERER_FUNCTION_FATAL))
          .append("\nerror message: ")
          .append(lynx::base::FormatString(fmt, std::forward<Args>(a)...));
  // Abort the renderer if it is running in debug mode but not enable log box.
  bool should_abort = tasm::LynxEnv::GetInstance().IsLynxDebugEnabled() &&
                      tasm::LynxEnv::GetInstance().IsDevToolEnabled() &&
                      !tasm::LynxEnv::GetInstance().IsLogBoxEnabled();
  return ctx->ReportFatalError(err_msg, should_abort,
                               error::E_MTS_RENDERER_FUNCTION_FATAL);
}

template <class... Args>
void RenderWarning(const char* fmt, Args&&... a) {
  auto error = lynx::base::LynxError(error::E_MTS_RENDERER_FUNCTION_ERROR, fmt,
                                     std::forward<Args>(a)...);
  lynx::base::ErrorStorage::GetInstance().SetError(std::move(error));
}

template <class... Args>
void ElementAPIError(const char* fmt, Args&&... a) {
  auto msg = lynx::base::FormatString(fmt, std::forward<Args>(a)...);
  auto error = base::LynxError(error::E_ELEMENT_API_ERROR, msg);
  base::ErrorStorage::GetInstance().SetError(std::move(error));
}

lepus::Value GetSystemInfoFromTasm(TemplateAssembler* tasm) {
  return tasm->GetSystemInfo();
}

bool ParseComposeElementKind(const lepus::Value& value, const char* function,
                             ComposeElementKind* result) {
  if (!value.IsNumber() || !std::isfinite(value.Number()) ||
      std::trunc(value.Number()) != value.Number() ||
      value.Number() < std::numeric_limits<int32_t>::min() ||
      value.Number() > std::numeric_limits<int32_t>::max()) {
    ElementAPIError("%s kind should be an integer", function);
    return false;
  }

  const auto kind = static_cast<ComposeElementKind>(value.Number());
  switch (kind) {
    case ComposeElementKind::kView:
    case ComposeElementKind::kText:
    case ComposeElementKind::kImage:
    case ComposeElementKind::kList:
    case ComposeElementKind::kSvg:
    case ComposeElementKind::kOverlay:
    case ComposeElementKind::kAnimaX:
    case ComposeElementKind::kInput:
    case ComposeElementKind::kTextarea:
    case ComposeElementKind::kCustom:
      *result = kind;
      return true;
    default:
      ElementAPIError(
          "%s kind should be View, Text, Image, List, Svg, Overlay, AnimaX, "
          "Input, Textarea or Custom",
          function);
      return false;
  }
}

bool IsElementTemplateHandle(const lepus::Value& value) {
  return value.IsRefCounted() &&
         value.RefCounted()->GetRefType() == lepus::RefType::kElementTemplate;
}

ElementTemplateInstance* GetElementTemplateInstanceFromValue(
    const lepus::Value& value) {
  if (!IsElementTemplateHandle(value)) {
    return nullptr;
  }
  return static_cast<ElementTemplateInstance*>(value.RefCounted().get());
}

Element* GetStyleSheetHost(const lepus::Value& value,
                           const ElementManager& manager) {
  if (!value.IsRefCounted()) {
    return nullptr;
  }
  auto ref = value.RefCounted();
  if (!ref || ref->GetRefType() != lepus::RefType::kElement) {
    return nullptr;
  }
  auto* host = static_cast<Element*>(ref.get());
  if (!host->IsFiberArch() || host->element_manager() != &manager) {
    return nullptr;
  }
  return host;
}

fml::RefPtr<SharedCSSFragmentWrapper> GetStyleSheetHandle(
    const lepus::Value& value) {
  if (!value.IsRefCounted()) {
    return nullptr;
  }
  auto ref = value.RefCounted();
  if (!ref || ref->GetRefType() != lepus::RefType::kCSSFragment) {
    return nullptr;
  }
  auto sheet = fml::static_ref_ptr_cast<SharedCSSFragmentWrapper>(ref);
  return sheet->fragment_ ? sheet.strongify() : nullptr;
}

std::optional<uint32_t> DecodeElementTemplateSlotIndex(
    const lepus::Value& value) {
  if (!value.IsNumber()) {
    return std::nullopt;
  }
  const auto index = value.Number();
  if (!std::isfinite(index) || index < 0 ||
      index > std::numeric_limits<uint32_t>::max() ||
      std::floor(index) != index) {
    return std::nullopt;
  }
  return static_cast<uint32_t>(index);
}

// Multiple FiberFlushElementTree calls may share the same PipelineOptions in
// unified pixel pipeline. Merge their resolve targets to the nearest common
// ancestor so earlier dirty subtrees are not lost by later target overwrites.
// Returning kInvalidTargetNodeId makes ResolveStyle fall back to root.
int32_t MergeResolveTarget(TemplateAssembler* tasm,
                           int32_t previous_target_node,
                           Element* incoming_target) {
  if (previous_target_node == PipelineOptions::kInvalidTargetNodeId ||
      incoming_target == nullptr) {
    return PipelineOptions::kInvalidTargetNodeId;
  }

  auto* page_proxy = tasm != nullptr ? tasm->page_proxy() : nullptr;
  if (page_proxy == nullptr || page_proxy->element_manager() == nullptr) {
    return PipelineOptions::kInvalidTargetNodeId;
  }

  auto* previous_target =
      page_proxy->element_manager()->node_manager()->Get(previous_target_node);
  if (previous_target == nullptr) {
    return PipelineOptions::kInvalidTargetNodeId;
  }

  std::unordered_set<int32_t> previous_ancestors;
  for (auto* node = previous_target; node != nullptr; node = node->parent()) {
    previous_ancestors.insert(node->impl_id());
  }

  for (Element* node = incoming_target; node != nullptr;
       node = node->parent()) {
    if (previous_ancestors.find(node->impl_id()) != previous_ancestors.end()) {
      return node->impl_id();
    }
  }

  return PipelineOptions::kInvalidTargetNodeId;
}

}  // namespace

#define LEPUS_MTS_CONTEXT() ctx
#define LEPUS_CONTEXT() runtime::MTSRuntime::ToContext(ctx)

#define RENDERER_FUNCTION_CC(name)                               \
  lepus::Value RendererFunctions::name(runtime::MTSContext* ctx, \
                                       lepus::Value* argv, int argc)

#define CONVERT_ARG(name, index) lepus::Value* name = argv + index;

#define CHECK_ARGC_EQ(name, count)                               \
  do {                                                           \
    if (argc != (count)) {                                       \
      return RenderFatal(LEPUS_CONTEXT(),                        \
                         #name " param size should be " #count); \
    }                                                            \
  } while (0)

#define CONVERT_ARG_AND_CHECK(name, index, Type, FunName)                \
  lepus::Value* name = argv + (index);                                   \
  do {                                                                   \
    if (!name->Is##Type()) {                                             \
      return RenderFatal(LEPUS_CONTEXT(),                                \
                         #FunName " param " #index " should be " #Type); \
    }                                                                    \
  } while (0)

#define CHECK_ARGC_GE(name, now_argc)                               \
  do {                                                              \
    if (argc < (now_argc)) {                                        \
      return RenderFatal(LEPUS_CONTEXT(),                           \
                         #name " param size should >= " #now_argc); \
    }                                                               \
  } while (0)

#define ARGC() argc

#define CONVERT(v) (*v)

#define DCONVERT(v) ((v)->ToLepusValue())

#define RETURN(v) return (v)
#define RETURN_UNDEFINED() return lepus::Value();

#define GET_TASM_POINTER() \
  static_cast<TemplateAssembler*>(LEPUS_CONTEXT()->GetDelegate())

#define CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(name, index, Type, FunName) \
  CONVERT_ARG(name, index);                                               \
  do {                                                                    \
    if (!name->Is##Type()) {                                              \
      ElementAPIError(#FunName " param " #index " should be " #Type);     \
      RETURN_UNDEFINED();                                                 \
    }                                                                     \
  } while (0);

#define CHECK_ILLEGAL_ATTRIBUTE_CONFIG(name, FunName)                 \
  if (name->IsAsyncResolveInvoked()) {                                \
    ElementAPIError(#name " already trigger async resolve, " #FunName \
                          " will be aborted");                        \
    RETURN_UNDEFINED();                                               \
  }

#define GET_IMPL_ID_AND_KEY(id, index_id, key, index_key, FuncName) \
  CONVERT_ARG_AND_CHECK(arg_id, index_id, Number, FuncName);        \
  CONVERT_ARG_AND_CHECK(arg_key, index_key, Number, FuncName);      \
  id = static_cast<int32_t>(arg_id->Number());                      \
  key = static_cast<uint64_t>(arg_key->Number());

/* Use this macro when fiber element is created. For example:
 ```
 auto& manager = self->page_proxy()->element_manager();
 auto element = manager->CreateFiberNode(arg0->String());

 ON_NODE_CREATE(element);
 RETURN(lepus::Value(element));
 ```
 */
#define ON_NODE_CREATE(node)                                             \
  {                                                                      \
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_ON_NODE_CREATE);            \
    EXEC_EXPR_FOR_INSPECTOR(GET_TASM_POINTER()                           \
                                ->page_proxy()                           \
                                ->element_manager()                      \
                                ->PrepareNodeForInspector(node.get());); \
  }

/* Use this macro when fiber element is modified, including its attributes,
 inline styles, classes, id and so on. For example:
 ```
 auto element =
 fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
 element->SetAttribute(arg1->String(), *arg2);

 ON_NODE_MODIFIED(element);
 ```
 */
#define ON_NODE_MODIFIED(node)                                                \
  {                                                                           \
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_ON_NODE_MODIFIED);               \
    EXEC_EXPR_FOR_INSPECTOR(GET_TASM_POINTER()                                \
                                ->page_proxy()                                \
                                ->element_manager()                           \
                                ->OnElementNodeSetForInspector(node.get());); \
  }

/* Use this macro when fiber element is added to another fiber element. For
 example:
 ```
 auto parent =
 fml::static_ref_ptr_cast<Element>(arg0->RefCounted()); auto child
 = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());
 parent->InsertNode(child);

 ON_NODE_ADDED(child);
 RETURN(lepus::Value(child));
 ```
 !!! Ensure that ON_NODE_ADDED is called after InsertNode !!!
 When calling ON_NODE_ADDED and ON_NODE_REMOVED, the relevant functions of the
 DevTool SDK will be invoked. In DevTool, it depends on parent and node to
 obtain the corresponding information to ensure that the DOM tree can be
 displayed correctly. Therefore, we need to ensure that ON_NODE_REMOVED is
 called before RemoveNode, and ON_NODE_ADDED is called after InsertNode. If
 ON_NODE_REMOVED is called after RemoveNode, the parent of the node is empty at
 this time, and DevTool cannot get the corresponding parent and accurate
 information. The same goes for calling ON_NODE_ADDED before InsertNode.
 */
#define ON_NODE_ADDED(node)                                  \
  {                                                          \
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_ON_NODE_ADDED); \
    EXEC_EXPR_FOR_INSPECTOR(                                 \
        GET_TASM_POINTER()                                   \
            ->page_proxy()                                   \
            ->element_manager()                              \
            ->CheckAndProcessSlotForInspector(node.get());   \
        GET_TASM_POINTER()                                   \
            ->page_proxy()                                   \
            ->element_manager()                              \
            ->OnElementNodeAddedForInspector(node.get()););  \
  }

/* Use this macro when fiber element is removed from the parent. For example:
 ```
 auto parent =
 fml::static_ref_ptr_cast<Element>(arg0->RefCounted()); auto child
 = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());

 ON_NODE_REMOVED(child);
 parent->RemoveNode(child);

 RETURN(lepus::Value(child));
 ```
 !!! Ensure that ON_NODE_REMOVED is called before RemoveNode !!!
 When calling ON_NODE_ADDED and ON_NODE_REMOVED, the relevant functions of the
 DevTool SDK will be invoked. In DevTool, it depends on parent and node to
 obtain the corresponding information to ensure that the DOM tree can be
 displayed correctly. Therefore, we need to ensure that ON_NODE_REMOVED is
 called before RemoveNode, and ON_NODE_ADDED is called after InsertNode. If
 ON_NODE_REMOVED is called after RemoveNode, the parent of the node is empty at
 this time, and DevTool cannot get the corresponding parent and accurate
 information. The same goes for calling ON_NODE_ADDED before InsertNode.
 */
#define ON_NODE_REMOVED(node)                                  \
  {                                                            \
    TRACE_EVENT(LYNX_TRACE_CATEGORY, DEVTOOL_ON_NODE_REMOVED); \
    EXEC_EXPR_FOR_INSPECTOR(                                   \
        GET_TASM_POINTER()                                     \
            ->page_proxy()                                     \
            ->element_manager()                                \
            ->OnElementNodeRemovedForInspector(node.get()););  \
  }

void UpdateComponentConfig(TemplateAssembler* tasm, RadonComponent* component) {
  component->UpdateSystemInfo(GetSystemInfoFromTasm(tasm));
}

RadonComponent* GetRadonComponent(runtime::MTSRuntime* context,
                                  lepus::Value* arg) {
  auto* tasm = static_cast<TemplateAssembler*>(context->GetDelegate());
  if (tasm->page_proxy()->HasRadonPage()) {
    RadonBase* base = reinterpret_cast<RadonBase*>(arg->CPoint());
    if (base->IsRadonPage() || base->IsRadonComponent()) {
      return static_cast<RadonComponent*>(base);
    }
  }
  return nullptr;
}

void InnerThemeReplaceParams(runtime::MTSContext* ctx, std::string& retStr,
                             lepus::Value* argv, int argc,
                             int paramStartIndex) {
  const int params_size = argc;
  int startPos = 0;
  do {
    const char* head = retStr.c_str();
    const char* start = strchr(head + startPos, '{');
    if (start == nullptr) break;
    const char* cur = start + 1;
    int index = 0;
    while (*cur >= '0' && *cur <= '9') {
      index = index * 10 + (*cur - '0');
      ++cur;
    }
    if (*cur != '}' || index < 0 || index >= params_size - paramStartIndex) {
      startPos = static_cast<int>(cur + 1 - head);
      continue;
    }

    CONVERT_ARG(param, paramStartIndex + index);
    std::ostringstream s;
    CONVERT(param).PrintValue(s, true);
    std::string lepusStr = s.str();
    const std::string newStr = retStr.substr(0, start - head) + lepusStr;
    startPos = static_cast<int>(newStr.size());
    const int endPos = static_cast<int>(cur + 1 - head);
    retStr = newStr + retStr.substr(endPos, retStr.size() - endPos);
  } while (static_cast<size_t>(startPos) < retStr.size());
}

lepus::Value InnerTranslateResourceForTheme(runtime::MTSContext* ctx,
                                            lepus::Value* argv, int argc,
                                            const char* keyIn) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, INNER_TRANSLATE_RESOURCE_FOR_THEME);
  const long params_size = argc;
  int res_start_index = 0;
  DCHECK(argc >= 1);
  if (argv->IsCPointer()) {
    DCHECK(argc >= 2);
    // ignore first cpointer param for TemplateAssembler
    res_start_index = 1;
  }
  auto* self = GET_TASM_POINTER();
  CONVERT_ARG(res_id, res_start_index);
  std::string ret = "";
  if (self && res_id->IsString()) {
    const auto& res_id_str = CONVERT(res_id).StdString();
    if (!res_id_str.empty()) {
      int param_start_index = res_start_index + 1;
      std::string key;
      if (keyIn && *keyIn) {
        key = keyIn;
      } else if (params_size > param_start_index) {
        ++param_start_index;
        CONVERT_ARG(theme_key, (res_start_index + 1));
        if (theme_key->IsString()) {
          key = theme_key->StdString();
        }
      }
      ret = self->TranslateResourceForTheme(res_id_str, key);
      if (param_start_index < params_size && !ret.empty()) {
        InnerThemeReplaceParams(ctx, ret, argv, argc, param_start_index);
      }
    }
  }
  return lepus::Value(std::move(ret));
}

/* Lepus Lynx API BEGIN */
RENDERER_FUNCTION_CC(GetTextInfo) {
  if (argc < 2) {
    LEPUS_CONTEXT()->ReportFatalError(
        "lynx.getTextInfo's parameter must >= 2!!", false,
        error::E_MTS_RENDERER_FUNCTION_FATAL);
    RETURN_UNDEFINED();
  }
  CONVERT_ARG(content, 0);
  if (!content->IsString()) {
    LEPUS_CONTEXT()->ReportFatalError(
        "lynx.getTextInfo's first parameter must be string!!", false,
        error::E_MTS_RENDERER_FUNCTION_FATAL);
    RETURN_UNDEFINED();
  }
  CONVERT_ARG(options, 1);
  if (!options->IsObject()) {
    LEPUS_CONTEXT()->ReportFatalError(
        "lynx.getTextInfo's second parameter must be object!!", false,
        error::E_MTS_RENDERER_FUNCTION_FATAL);
    RETURN_UNDEFINED();
  }
  options->SetProperty(BASE_STATIC_STRING(kPixelRatio),
                       lepus::Value(GET_TASM_POINTER()->GetDevicePixelRatio()));
  auto text_info =
      GET_TASM_POINTER()
          ->page_proxy()
          ->element_manager()
          ->painting_context()
          ->impl()
          ->GetTextInfo(content->StdString(), pub::ValueImplLepus(*options));
  return pub::ValueUtils::ConvertValueToLepusValue(*text_info);
}

RENDERER_FUNCTION_CC(SetSessionStorageItem) {
  CHECK_ARGC_EQ(SetSessionStorageItem, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, SetSessionStorageItem);
  CONVERT_ARG_AND_CHECK(arg1, 1, Object, SetSessionStorageItem);
  auto* tasm = GET_TASM_POINTER();
  auto white_board_delegate = tasm->GetWhiteBoardDelegate();
  if (white_board_delegate) {
    white_board_delegate->SetSessionStorageItem(arg0->StdString(),
                                                arg1->ToLepusValue());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(GetSessionStorageItem) {
  CHECK_ARGC_EQ(GetSessionStorageItem, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, GetSessionStorageItem);
  auto* tasm = GET_TASM_POINTER();
  auto white_board_delegate = tasm->GetWhiteBoardDelegate();
  if (white_board_delegate) {
    return white_board_delegate->GetSessionStorageItem(arg0->StdString());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SubscribeSessionStorage) {
  CHECK_ARGC_EQ(SubscribeSessionStorage, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, SubscribeSessionStorage);
  CONVERT_ARG_AND_CHECK(arg1, 1, Number, SubscribeSessionStorage);
  CONVERT_ARG_AND_CHECK(arg2, 2, Callable, SubscribeSessionStorage);
  auto* tasm = GET_TASM_POINTER();
  auto white_board_delegate = tasm->GetWhiteBoardDelegate();
  if (white_board_delegate) {
    white_board_delegate->SubscribeLepusSessionStorage(arg0->StdString(),
                                                       arg1->Number(), *arg2);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(UnsubscribeSessionStorage) {
  CHECK_ARGC_EQ(UnsubscribeSessionStorage, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, UnsubscribeSessionStorage);
  CONVERT_ARG_AND_CHECK(arg1, 1, Number, UnsubscribeSessionStorage);
  auto* tasm = GET_TASM_POINTER();
  auto white_board_delegate = tasm->GetWhiteBoardDelegate();
  if (white_board_delegate) {
    white_board_delegate->UnsubscribeLepusSessionStorage(arg0->StdString(),
                                                         arg1->Number());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(StopExposure) {
  CHECK_ARGC_EQ(StopExposure, 1);
  lepus::Value* options = nullptr;
  if (argc == 1) {
    CONVERT_ARG(arg0, 0);
    if (!arg0->IsEmpty() && !arg0->IsObject()) {
      LEPUS_CONTEXT()->ReportFatalError(
          "lynx.stopExposure's first parameter must be empty or an object!",
          false, error::E_MTS_RENDERER_FUNCTION_FATAL);
      RETURN_UNDEFINED();
    }
    options = arg0;
  }

  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }
  GET_TASM_POINTER()
      ->page_proxy()
      ->element_manager()
      ->painting_context()
      ->impl()
      ->StopExposure(pub::ValueImplLepus(options ? *options : lepus::Value()));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ResumeExposure) {
  CHECK_ARGC_EQ(ResumeExposure, 0);
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }
  GET_TASM_POINTER()
      ->page_proxy()
      ->element_manager()
      ->painting_context()
      ->impl()
      ->ResumeExposure();
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(GetDevTool) {
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(tasm->GetContextProxy(runtime::ContextProxy::Type::kDevTool)
             ->GetBinding(LEPUS_CONTEXT()));
}

RENDERER_FUNCTION_CC(GetJSContext) {
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(tasm->GetContextProxy(runtime::ContextProxy::Type::kJSContext)
             ->GetBinding(LEPUS_CONTEXT()));
}

RENDERER_FUNCTION_CC(GetCoreContext) {
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(tasm->GetContextProxy(runtime::ContextProxy::Type::kCoreContext)
             ->GetBinding(LEPUS_CONTEXT()));
}

RENDERER_FUNCTION_CC(GetUIContext) {
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(tasm->GetContextProxy(runtime::ContextProxy::Type::kUIContext)
             ->GetBinding(LEPUS_CONTEXT()));
}

RENDERER_FUNCTION_CC(GetNative) {
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(tasm->GetContextProxy(runtime::ContextProxy::Type::kNative)
             ->GetBinding(LEPUS_CONTEXT()));
}

RENDERER_FUNCTION_CC(GetEngine) {
  auto* tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(tasm->GetContextProxy(runtime::ContextProxy::Type::kEngine)
             ->GetBinding(LEPUS_CONTEXT()));
}

RENDERER_FUNCTION_CC(GetCustomSectionSync) {
  CHECK_ARGC_GE(GetCustomSectionSync, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, GetCustomSectionSync);
  std::string bundle_name = tasm::DEFAULT_ENTRY_NAME;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(arg1, 1, String, GetCustomSectionSync);
    bundle_name = arg1->StdString();
  }

  auto* tasm = GET_TASM_POINTER();
  if (tasm) {
    RETURN(tasm->GetCustomSectionByKey(arg0->StdString(), bundle_name));
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(LoadScript) {
  if (!LEPUS_CONTEXT()->IsLepusNGContext()) {
    RETURN_UNDEFINED();
  }
  CHECK_ARGC_GE(LoadScript, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, LoadScript);

  std::string bundle_name = tasm::DEFAULT_ENTRY_NAME;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(arg1, 1, Object, LoadScript);
    BASE_STATIC_STRING_DECL(kBundleName, "bundleName");
    if (arg1->Contains(kBundleName) &&
        arg1->GetProperty(kBundleName).IsString()) {
      bundle_name = arg1->GetProperty(kBundleName).StdString();
    }
  }

  auto* tasm = GET_TASM_POINTER();
  if (tasm) {
    auto url = arg0->StdString();
    auto bundle = tasm->FindTemplateBundle(bundle_name);
    auto source_code = bundle ? bundle->GetCustomSection(url) : lepus::Value();
    lepus::Value res;
    if (source_code.IsByteArray()) {
      auto byte_array = source_code.ByteArray();
      if (LEPUS_MTS_CONTEXT()->is_debug_enabled()) {
        auto section_debug_info_url = bundle->GetCustomSectionDebugInfoURL(url);
        if (!section_debug_info_url.empty()) {
          LEPUS_CONTEXT()->SetDebugInfoURL(section_debug_info_url, url);
        }
      }
      LEPUS_CONTEXT()->EvalBinary(byte_array->GetPtr(), byte_array->GetLength(),
                                  res, url.c_str());
      return res;
    } else if (source_code.IsString()) {
      auto plain_source = source_code.StdString();
      LEPUS_CONTEXT()->EvalBuf(plain_source.c_str(), plain_source.length(), res,
                               url.c_str());
      return res;
    } else {
      static const std::string error_msg_prefix =
          "lynx.loadScript's script is ";
      static constexpr char error_msg_suffix[] =
          "key: %s, bundleName: %s, scriptType: %d";
      std::string error_msg;
      if (source_code.IsEmpty()) {
        error_msg = error_msg_prefix + "empty.";
      } else {
        error_msg = error_msg_prefix + "not bytecode or string.";
      }
      return RenderFatal(LEPUS_CONTEXT(),
                         (error_msg + error_msg_suffix).c_str(), url.c_str(),
                         bundle_name.c_str(), source_code.Type());
    }
  }
  RETURN_UNDEFINED();
}

/* Lepus Lynx API END */
/* ResponseHandler Lynx API BEGIN */
RENDERER_FUNCTION_CC(FetchBundle) {
  CHECK_ARGC_GE(FetchBundle, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, FetchBundle);
  auto bundle_url = arg0->StdString();
  lepus::Value options;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(arg1, 1, Object, FetchBundle);
    options.SetTable(arg1->Table());
  }

  auto* self = GET_TASM_POINTER();
  auto response_promise =
      std::make_shared<runtime::ResponsePromise<BundleResourceInfo>>();
  self->FetchBundle(bundle_url, response_promise);
  auto response_handler = fml::MakeRefCounted<tasm::ResponseHandlerInLepus>(
      self->GetDelegate(), bundle_url, std::move(response_promise));
  return ResponseHandlerInLepus::GetBindingObject(LEPUS_CONTEXT(),
                                                  response_handler);
}

RENDERER_FUNCTION_CC(WaitingForResponse) {
  CHECK_ARGC_GE(WaitingForResponse, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, WaitingForResponse);
  auto binding_proxy = LEPUS_CONTEXT()->GetCurrentThis(argv, argc - 1);
  ResponseHandlerInLepus* response_handler =
      ResponseHandlerInLepus::GetResponseHandlerFromLepusValue(binding_proxy);
  auto bundle_info = response_handler->WaitAndGetResource(arg0->Number());
  return bundle_info.ConvertToLepusValue();
}

RENDERER_FUNCTION_CC(AddListenerForResponse) {
  CHECK_ARGC_GE(AddListenerForResponse, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Callable, AddListenerForResponse);
  auto* context = LEPUS_CONTEXT();
  auto binding_proxy = context->GetCurrentThis(argv, argc - 1);
  ResponseHandlerInLepus* response_handler =
      ResponseHandlerInLepus::GetResponseHandlerFromLepusValue(binding_proxy);
  // Keep the JS function on MTS even if the resource thread drops the listener.
  const auto& manager = context->GetCallbackManager();
  auto task_id =
      manager->CacheTask(context, std::make_unique<lepus::Value>(*arg0));
  response_handler->AddResourceListener(
      [weak_manager = std::weak_ptr<LepusCallbackManager>(manager),
       task_id](tasm::BundleResourceInfo bundle_info) {
        if (auto manager = weak_manager.lock()) {
          manager->InvokeTask(task_id, bundle_info.ConvertToLepusValue());
        }
      });
  RETURN_UNDEFINED()
}

/* ResponseHandler Lynx API END */

/* NativeModules Lynx API BEGIN */
RENDERER_FUNCTION_CC(GetModule) {
  CHECK_ARGC_GE(GetModule, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, GetModule);
  auto module_name = arg0->StdString();
  auto* tasm = GET_TASM_POINTER();
  return tasm->GetModule(LEPUS_CONTEXT(), module_name);
}

RENDERER_FUNCTION_CC(InvokeModuleMethod) {
  auto lepus_value = LEPUS_CONTEXT()->GetCurrentThis(argv, argc - 1);
  lepus::LynxLepusModule* runtime_module =
      lepus::LynxLepusModule::ToRuntimeValue(lepus_value);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, InvokeModuleMethod);
  std::string method_name = arg0->StdString();
  int param_count = -1;
  // argv[0]:method_name  , argv[1] start:method params
  lepus::Value* param_start = argv + 1;
  if (LEPUS_CONTEXT()->IsVMContext()) {
    // in VMContext , argv[argc - 1] is current this
    param_count = argc - 2;
  } else if (LEPUS_CONTEXT()->IsLepusNGContext()) {
    param_count = argc - 1;
  }
  if (param_count > -1) {
    return runtime_module->InvokeMethod(LEPUS_CONTEXT(), method_name,
                                        param_start, param_count);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(LoadStyleSheet) {
  CHECK_ARGC_GE(LoadStyleSheet, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, LoadStyleSheet);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, LoadStyleSheet);

  std::string key = arg0->StdString();
  std::string bundle_name = arg1->StdString();

  auto* tasm = GET_TASM_POINTER();
  if (!tasm) RETURN_UNDEFINED();

  auto entry = tasm->FindTemplateEntry(DEFAULT_ENTRY_NAME);
  const auto& options = entry->compile_options();

  auto bundle = tasm->FindTemplateBundle(bundle_name);

  if (!bundle) {
    LOGI("FindTemplateBundle failed, bundle_name: " << bundle_name);
    RETURN_UNDEFINED();
  }
  const auto& bundle_options = bundle->GetCompileOptions();
  if (lynx::base::Version(bundle_options.target_sdk_version_) > LYNX_VERSION ||
      options.enable_css_parser_ != bundle_options.enable_css_parser_ ||
      options.enable_css_selector_ != bundle_options.enable_css_selector_ ||
      options.enable_css_invalidation_ !=
          bundle_options.enable_css_invalidation_ ||
      options.enable_css_strict_mode_ !=
          bundle_options.enable_css_strict_mode_ ||
      options.enable_css_variable_ != bundle_options.enable_css_variable_) {
    LOGI(
        "LoadStyleSheet failed, the compile options in the bundle is not "
        "compatible with the current page config.");
    RETURN_UNDEFINED();
  }

  const auto& runtime_config = tasm->GetPageConfig();
  const bool page_inline_variables =
      runtime_config && runtime_config->GetEnableCSSInlineVariables();
  auto fragment =
      bundle->GetCustomSectionStyleSheet(key, page_inline_variables);
  if (!fragment) {
    auto decode_options = bundle_options;
    const auto& page_config = bundle->GetPageConfig();
    // These fields are derived from page config at compile/decode time and are
    // not serialized into the template header. See
    // LynxBinaryConfigDecoder::UpdateCSSConfigs().
    // TODO: Unify this with UpdateCSSConfigs() to avoid config drift between
    // normal template decoding and runtime stylesheet loading.
    if (page_config) {
      decode_options.enable_parse_int_flex_ =
          page_config->GetEnableParseIntFlex();
      decode_options.enable_flex_basis_zero_percent_ =
          page_config->GetEnableFlexBasisZeroPercent();
      decode_options.enable_grid_placement_shorthands_ =
          page_config->GetEnableGridPlacementShorthands();
      decode_options.enable_css_rule_ = page_config->GetEnableCSSRule();
    }

    fragment = LynxBinaryBaseCSSReader::DecodeCustomSectionStyleSheet(
        bundle->GetCustomSection(key), decode_options, page_inline_variables,
        /*enable_pre_process_attributes=*/false);
    if (!fragment) {
      LOGI("LoadStyleSheet failed to decode custom section: " << key);
      RETURN_UNDEFINED();
    }
  }

  // The fragment can be shared across views, but the handle caches JS objects
  // for one runtime and identifies a single load when removing a stylesheet.
  RETURN(lepus::Value(
      fml::MakeRefCounted<SharedCSSFragmentWrapper>(std::move(fragment))));
}

RENDERER_FUNCTION_CC(AttachShadowRoot) {
  if (argc != 1) RETURN(lepus::Value(false));
  auto* tasm = GET_TASM_POINTER();
  if (!tasm) RETURN(lepus::Value(false));
  auto& manager = tasm->page_proxy()->element_manager();
  if (!manager) RETURN(lepus::Value(false));
  auto* host = GetStyleSheetHost(argv[0], *manager);
  RETURN(lepus::Value(host && manager->AttachShadowRoot(host)));
}

RENDERER_FUNCTION_CC(AdoptStyleSheet) {
  if (argc < 1) RETURN_UNDEFINED();
  auto* tasm = GET_TASM_POINTER();
  if (!tasm) RETURN_UNDEFINED();
  auto& manager = tasm->page_proxy()->element_manager();
  if (!manager) RETURN_UNDEFINED();
  Element* host = nullptr;
  auto sheet = GetStyleSheetHandle(argv[0]);
  if (!sheet) {
    if (argc != 2) RETURN_UNDEFINED();
    host = GetStyleSheetHost(argv[0], *manager);
    if (!host || !host->HasShadowRoot()) {
      RETURN_UNDEFINED();
    }
    sheet = GetStyleSheetHandle(argv[1]);
    if (!sheet) RETURN_UNDEFINED();
  }
  manager->AdoptStyleSheet(std::move(sheet), host);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ReplaceStyleSheets) {
  if (argc != 1 && argc != 2) RETURN(lepus::Value(false));
  const auto& list = argv[argc - 1];
  if (!list.IsArrayOrJSArray()) {
    LOGI("ReplaceStyleSheets: Expected an array");
    RETURN(lepus::Value(false));
  }
  auto* tasm = GET_TASM_POINTER();
  if (!tasm) RETURN(lepus::Value(false));
  auto& manager = tasm->page_proxy()->element_manager();
  if (!manager) RETURN(lepus::Value(false));
  auto* host = argc == 2 ? GetStyleSheetHost(argv[0], *manager) : nullptr;
  if (argc == 2 && (!host || !host->HasShadowRoot())) {
    RETURN(lepus::Value(false));
  }

  // Validate and parse the whole update before changing the current set.
  std::vector<fml::RefPtr<SharedCSSFragmentWrapper>> sheets;
  for (int i = 0; i < list.GetLength(); ++i) {
    const auto value = list.GetProperty(static_cast<uint32_t>(i));
    if (value.IsString()) {
      auto entry = tasm->FindTemplateEntry(DEFAULT_ENTRY_NAME);
      if (!entry || !entry->compile_options().enable_css_selector_) {
        LOGI("ReplaceStyleSheets: CSS text requires standard selectors");
        RETURN(lepus::Value(false));
      }
      if (!host) {
        auto& stylesheet_manager = entry->GetStyleSheetManager();
        auto* base_fragment =
            stylesheet_manager
                ? stylesheet_manager->GetCSSStyleSheetForComponent(0)
                : nullptr;
        if (!base_fragment || !base_fragment->enable_css_selector()) {
          LOGI(
              "ReplaceStyleSheets: CSS text requires a standard-selector base "
              "stylesheet");
          RETURN(lepus::Value(false));
        }
      }
      auto result =
          ParseLynxMLStyle(value.StdString(), entry->compile_options());
      if (!result.success) {
        LOGI("ReplaceStyleSheets: " << result.error);
        RETURN(lepus::Value(false));
      }
      if (result.fragment) {
        sheets.push_back(fml::MakeRefCounted<SharedCSSFragmentWrapper>(
            std::move(result.fragment)));
      }
    } else if (auto sheet = GetStyleSheetHandle(value)) {
      sheets.push_back(std::move(sheet));
    } else {
      LOGI("ReplaceStyleSheets: Expected CSS text or stylesheet handles");
      RETURN(lepus::Value(false));
    }
  }
  RETURN(lepus::Value(manager->ReplaceStyleSheets(std::move(sheets), host)));
}

RENDERER_FUNCTION_CC(RemoveStyleSheet) {
  if (argc != 1 && argc != 2) RETURN(lepus::Value(false));
  auto* tasm = GET_TASM_POINTER();
  if (!tasm) RETURN(lepus::Value(false));
  auto& manager = tasm->page_proxy()->element_manager();
  if (!manager) RETURN(lepus::Value(false));
  auto sheet = GetStyleSheetHandle(argv[argc - 1]);
  if (!sheet) RETURN(lepus::Value(false));
  auto* host = argc == 2 ? GetStyleSheetHost(argv[0], *manager) : nullptr;
  if (argc == 2 && (!host || !host->HasShadowRoot())) {
    RETURN(lepus::Value(false));
  }
  RETURN(lepus::Value(manager->RemoveStyleSheet(sheet, host)));
}

/* NativeModule Lynx API END */

RENDERER_FUNCTION_CC(FiberAddEventListener) {
  // parameter size = 4
  // [0] RefCounted -> Element or Compose handle
  // [1] String -> name
  // [2] Function -> callback
  // [3] Object -> options
  CHECK_ARGC_GE(FiberAddEventListener, 4);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberAddEventListener);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(name, 1, String, FiberAddEventListener);
  CONVERT_ARG(callback, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(options, 3, Object,
                                        FiberAddEventListener);

  auto* tasm = GET_TASM_POINTER();
  BASE_STATIC_STRING_DECL(kCapture, "capture");
  BASE_STATIC_STRING_DECL(kOnce, "once");
  BASE_STATIC_STRING_DECL(kPassive, "passive");
  BASE_STATIC_STRING_DECL(kSignal, "signal");
  BASE_STATIC_STRING_DECL(kClosureType, "closure_type");
  BASE_STATIC_STRING_DECL(kBindType, "bind_type");
  auto element = GetComposeContentOrFiberElementFromValue(*arg0);
  bool capture = options->Contains(kCapture)
                     ? options->GetProperty(kCapture).Bool()
                     : false;
  bool once =
      options->Contains(kOnce) ? options->GetProperty(kOnce).Bool() : false;
  bool passive = options->Contains(kPassive)
                     ? options->GetProperty(kPassive).Bool()
                     : false;
  bool signal =
      options->Contains(kSignal) ? options->GetProperty(kSignal).Bool() : false;
  event::ClosureEventListener::ClosureType closure_type =
      options->Contains(kClosureType)
          ? static_cast<event::ClosureEventListener::ClosureType>(
                options->GetProperty(kClosureType).Number())
          : event::ClosureEventListener::ClosureType::kNone;
  event::Event::BindType bind_type =
      options->Contains(kBindType)
          ? static_cast<event::Event::BindType>(
                options->GetProperty(kBindType).Number())
          : event::Event::BindType::kBubble;

  // sync event sets to the platform
  element->SetJSEventHandler(name->String(), base::String(), base::String());

  // for addEventListener
  if (callback->IsCallable() &&
      closure_type == event::ClosureEventListener::ClosureType::kNone) {
    element->AddEventListener(
        name->StdString(),
        std::make_unique<LepusClosureEventListener>(
            LEPUS_CONTEXT(), *callback,
            event::EventListener::Options(
                capture, once, passive, signal, false,
                bind_type == event::Event::BindType::kGlobalBind)));
    RETURN_UNDEFINED();
  }

  bool is_capture = bind_type == event::Event::BindType::kCapture;
  bool is_capture_catch = bind_type == event::Event::BindType::kCaptureCatch;
  bool is_bubble_catch = bind_type == event::Event::BindType::kBubbleCatch;
  bool is_global_bind = bind_type == event::Event::BindType::kGlobalBind;

  // for bind or main-thread:bind
  if (callback->IsCallable() &&
      closure_type == event::ClosureEventListener::ClosureType::kCore) {
    element->AddEventListener(
        name->StdString(),
        std::make_unique<LepusClosureEventListener>(
            LEPUS_CONTEXT(), *callback,
            event::EventListener::Options(
                is_capture || is_capture_catch, false, false, false,
                is_capture_catch || is_bubble_catch, is_global_bind)));
    RETURN_UNDEFINED();
  }

  // for native:bind
  if (callback->IsString() &&
      closure_type == event::ClosureEventListener::ClosureType::kClient) {
    auto handler_name = callback->StdString();
    element->AddEventListener(
        name->StdString(),
        std::make_unique<event::ClosureEventListener>(
            [tasm, handler_name](lepus::Value args) {
              const auto& args_array = args.Array();
              if (args.IsArray() && args_array->size() == 3) {
                BASE_STATIC_STRING_DECL(kMethod, "method");
                BASE_STATIC_STRING_DECL(kArgs, "args");
                const auto& event_detail = lepus::Dictionary::Create();
                event_detail->SetValue(kMethod, handler_name);
                event_detail->SetValue(kArgs, args_array->get(1));
                tasm->OnLynxEvent(lepus::Value(event_detail));
              }
            },
            event::EventListener::Options(
                is_capture || is_capture_catch, false, false, false,
                is_capture_catch || is_bubble_catch, is_global_bind),
            event::ClosureEventListener::ClosureType::kClient, *callback));
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberRemoveEventListener) {
  // parameter size = 4
  // [0] RefCounted -> Element or Compose handle
  // [1] String -> name
  // [2] Function -> callback
  // [3] Object -> options
  CHECK_ARGC_GE(FiberRemoveEventListener, 4);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberRemoveEventListener);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(name, 1, String,
                                        FiberRemoveEventListener);
  CONVERT_ARG(callback, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(options, 3, Object,
                                        FiberRemoveEventListener);

  BASE_STATIC_STRING_DECL(kCapture, "capture");
  BASE_STATIC_STRING_DECL(kClosureType, "closure_type");
  BASE_STATIC_STRING_DECL(kBindType, "bind_type");
  auto element = GetComposeContentOrFiberElementFromValue(*arg0);
  bool capture = options->Contains(kCapture)
                     ? options->GetProperty(kCapture).Bool()
                     : false;
  event::ClosureEventListener::ClosureType closure_type =
      options->Contains(kClosureType)
          ? static_cast<event::ClosureEventListener::ClosureType>(
                options->GetProperty(kClosureType).Number())
          : event::ClosureEventListener::ClosureType::kNone;
  event::Event::BindType bind_type =
      options->Contains(kBindType)
          ? static_cast<event::Event::BindType>(
                options->GetProperty(kBindType).Number())
          : event::Event::BindType::kBubble;

  // sync event sets to the platform
  element->RemoveEvent(name->String(), base::String());

  // for removeEventListener
  if (closure_type == event::ClosureEventListener::ClosureType::kNone) {
    element->RemoveEventListener(
        name->StdString(),
        std::make_unique<LepusClosureEventListener>(
            LEPUS_CONTEXT(), *callback,
            event::EventListener::Options(
                capture, false, false, false, false,
                bind_type == event::Event::BindType::kGlobalBind)));
  }

  bool is_capture = bind_type == event::Event::BindType::kCapture;
  bool is_capture_catch = bind_type == event::Event::BindType::kCaptureCatch;
  bool is_bubble_catch = bind_type == event::Event::BindType::kBubbleCatch;
  bool is_global_bind = bind_type == event::Event::BindType::kGlobalBind;

  // for bind or main-thread:bind
  if (closure_type == event::ClosureEventListener::ClosureType::kCore) {
    element->RemoveEventListener(
        name->StdString(),
        std::make_unique<LepusClosureEventListener>(
            LEPUS_CONTEXT(), *callback,
            event::EventListener::Options(
                is_capture || is_capture_catch, false, false, false,
                is_capture_catch || is_bubble_catch, is_global_bind)));
  }

  // for native:bind
  if (closure_type == event::ClosureEventListener::ClosureType::kClient) {
    element->RemoveEventListener(
        name->StdString(),
        std::make_unique<event::ClosureEventListener>(
            [](lepus::Value args) {},
            event::EventListener::Options(
                is_capture || is_capture_catch, false, false, false,
                is_capture_catch || is_bubble_catch, is_global_bind),
            event::ClosureEventListener::ClosureType::kClient, *callback));
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberRemoveEventListeners) {
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberRemoveEventListeners, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberRemoveEventListeners);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());

  // sync event sets to the platform
  element->RemoveAllEvents();
  element->GetEventListenerMap()->RemoveAll();

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberCreateEvent) {
  // parameter size = 4
  // [0] Number -> type
  // [1] String -> name
  // [2] Object -> options
  // [3] Object -> detail
  CHECK_ARGC_GE(FiberCreateEvent, 4);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(type, 0, Number, FiberCreateEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(name, 1, String, FiberCreateEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(options, 2, Object, FiberCreateEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(detail, 3, Object, FiberCreateEvent);

  BASE_STATIC_STRING_DECL(kCapture, "capture");
  BASE_STATIC_STRING_DECL(kBubbles, "bubbles");
  BASE_STATIC_STRING_DECL(kCancelable, "cancelable");
  BASE_STATIC_STRING_DECL(kComposed, "composed");
  bool capture = options->Contains(kCapture)
                     ? options->GetProperty(kCapture).Bool()
                     : false;
  bool bubbles = options->Contains(kBubbles)
                     ? options->GetProperty(kBubbles).Bool()
                     : false;
  bool cancelable = options->Contains(kCancelable)
                        ? options->GetProperty(kCancelable).Bool()
                        : false;
  bool composed = options->Contains(kComposed)
                      ? options->GetProperty(kComposed).Bool()
                      : false;
  int64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  auto event = fml::MakeRefCounted<event::Event>(
      name->StdString(), timestamp,
      static_cast<event::Event::EventType>(type->Number()),
      static_cast<event::Event::Capture>(capture),
      static_cast<event::Event::Bubbles>(bubbles),
      static_cast<event::Event::Cancelable>(cancelable),
      static_cast<event::Event::ComposedMode>(composed),
      event::Event::PhaseType::kNone, *detail);

  RETURN(lepus::Value(std::move(event)));
}

RENDERER_FUNCTION_CC(FiberDispatchEvent) {
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] RefCounted -> event
  CHECK_ARGC_GE(FiberDispatchEvent, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberDispatchEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted,
                                        FiberDispatchEvent);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto event = fml::static_ref_ptr_cast<event::Event>(arg1->RefCounted());
  bool res = event::EventDispatcher::DispatchEvent(*element.get(), event)
                 .cancel_type == event::EventCancelType::kNotCanceled;

  RETURN(lepus::Value(res));
}

RENDERER_FUNCTION_CC(FiberStopPropagation) {
  // parameter size = 1
  // [0] RefCounted -> event
  CHECK_ARGC_GE(FiberStopPropagation, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberStopPropagation);

  auto event = fml::static_ref_ptr_cast<event::Event>(arg0->RefCounted());
  event->set_is_stop_propagation(true);

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberStopImmediatePropagation) {
  // parameter size = 1
  // [0] RefCounted -> event
  CHECK_ARGC_GE(FiberStopImmediatePropagation, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberStopImmediatePropagation);

  auto event = fml::static_ref_ptr_cast<event::Event>(arg0->RefCounted());
  event->set_is_stop_immediate_propagation(true);

  RETURN_UNDEFINED();
}

/* ContextProxy API BEGIN */
RENDERER_FUNCTION_CC(RuntimeAddEventListener) {
  CHECK_ARGC_GE(RuntimeAddEventListener, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, RuntimeAddEventListener);
  CONVERT_ARG_AND_CHECK(arg1, 1, Callable, RuntimeAddEventListener);

  ContextProxyInLepus* context_proxy =
      ContextProxyInLepus::GetContextProxyFromLepusValue(
          LEPUS_CONTEXT()->GetCurrentThis(argv, argc - 1));
  if (context_proxy == nullptr) {
    RenderFatal(LEPUS_CONTEXT(),
                "DispatchEvent failed since the context_proxy is nullptr!");
    RETURN_UNDEFINED();
  }

  context_proxy->AddEventListener(
      arg0->StdString(),
      std::make_unique<LepusClosureEventListener>(LEPUS_CONTEXT(), *arg1));

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(RuntimeRemoveEventListener) {
  CHECK_ARGC_GE(RuntimeRemoveEventListener, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, RuntimeRemoveEventListener);
  CONVERT_ARG_AND_CHECK(arg1, 1, Callable, RuntimeRemoveEventListener);

  ContextProxyInLepus* context_proxy =
      ContextProxyInLepus::GetContextProxyFromLepusValue(
          LEPUS_CONTEXT()->GetCurrentThis(argv, argc - 1));
  if (context_proxy == nullptr) {
    RenderFatal(LEPUS_CONTEXT(),
                "DispatchEvent failed since the context_proxy is nullptr!");
    RETURN_UNDEFINED();
  }

  context_proxy->RemoveEventListener(
      arg0->StdString(),
      std::make_unique<LepusClosureEventListener>(LEPUS_CONTEXT(), *arg1));

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(PostMessage) {
  CHECK_ARGC_GE(PostMessage, 1);
  CONVERT_ARG(arg0, 0);

  ContextProxyInLepus* context_proxy =
      ContextProxyInLepus::GetContextProxyFromLepusValue(
          LEPUS_CONTEXT()->GetCurrentThis(argv, argc - 1));
  if (context_proxy == nullptr) {
    RenderFatal(LEPUS_CONTEXT(),
                "DispatchEvent failed since the context_proxy is nullptr!");
    RETURN_UNDEFINED();
  }

  context_proxy->PostMessage(*arg0);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(DispatchEvent) {
  CHECK_ARGC_GE(DispatchEvent, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, DispatchEvent);

  ContextProxyInLepus* context_proxy =
      ContextProxyInLepus::GetContextProxyFromLepusValue(
          LEPUS_CONTEXT()->GetCurrentThis(argv, argc - 1));
  if (context_proxy == nullptr) {
    RenderFatal(LEPUS_CONTEXT(),
                "DispatchEvent failed since the context_proxy is nullptr!");
    RETURN_UNDEFINED();
  }

  auto kType = BASE_STATIC_STRING(runtime::kType);
  if (!arg0->Contains(kType) || !arg0->GetProperty(kType).IsString()) {
    RenderFatal(LEPUS_CONTEXT(),
                "DispatchEvent failed since the arg0 must contain type and the "
                "value must be string!");
    RETURN_UNDEFINED();
  }

  if (!arg0->Contains(BASE_STATIC_STRING(runtime::kData))) {
    RenderFatal(LEPUS_CONTEXT(),
                "DispatchEvent failed since the arg0 must contain data!");
    RETURN_UNDEFINED();
  }

  auto event = context_proxy->CreateMessageEvent(*arg0);
  context_proxy->DispatchEvent(std::move(event));

  RETURN_UNDEFINED();
}

void ModifyStyleSheetByIdHelper(
    TemplateAssembler* tasm, const std::string& entry_name, int32_t id,
    std::unique_ptr<SharedCSSFragment> style_sheet) {
  const auto& style_sheet_manager = tasm->style_sheet_manager(entry_name);
  if (!style_sheet) {
    style_sheet_manager->RemoveSharedCSSFragment(id);
  } else {
    // SharedCSSFragment has id_ field so no id is required
    style_sheet_manager->ReplaceSharedCSSFragment(std::move(style_sheet));
  }

  // After replacement/deletion above the CSSFragment held by FiberElement will
  // become a wild ptr, need clear all style_sheet of entire tree
  // so that replaced CSSFragment can be re-obtained
  const auto& element_manager = tasm->page_proxy()->element_manager();
  element_manager->InvalidateCascadeLayerMapCache();
  auto root = element_manager->root();
  if (root) {
    root->ApplyFunctionRecursive([](auto element) {
      element->ResetStyleSheet();
      element->MarkStyleDirty(false);
    });
  }
}

RENDERER_FUNCTION_CC(ReplaceStyleSheetByIdWithBase64) {
  auto* self = GET_TASM_POINTER();
  // parameter size = 2
  // [0] Number -> css id
  // [1] String -> base64-encoded css fragment binary
  // [2] String|Undefined -> optional, entry_name

  CHECK_ARGC_GE(ReplaceStyleSheetByIdWithBase64, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, ReplaceStyleSheetByIdWithBase64);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, ReplaceStyleSheetByIdWithBase64);
  std::string entry_name = DEFAULT_ENTRY_NAME;
  if ((argc > 3 && LEPUS_CONTEXT()->IsVMContext()) ||
      (argc > 2 && !LEPUS_CONTEXT()->IsVMContext())) {
    CONVERT_ARG_AND_CHECK(arg2, 2, String, ReplaceStyleSheetByIdWithBase64);
    entry_name = arg2->StdString();
  }

  auto base64_buffer = arg1->StdString();
  lynx_modp_b64_decode(base64_buffer);
  auto input_stream = std::make_unique<lepus::ByteArrayInputStream>(
      std::vector<uint8_t>(base64_buffer.begin(), base64_buffer.end()));
  auto reader = TemplateBinaryReader(std::move(input_stream));

  const auto id = static_cast<int32_t>(arg0->Number());

  reader.Decode();
  if (!reader.template_bundle()
           .GetCSSStyleManager()
           ->IsSharedCSSFragmentDecoded(id)) {
    reader.DecodeCSSFragmentByIdInRender(id);
  }

  // CSSStyleSheetManager hold by this reader is never shared
  // so we can manipulate it without lock
  auto fragment_handle = reader.template_bundle()
                             .GetCSSStyleManager()
                             ->GetCSSFragmentMap()
                             ->extract(id);
  if (fragment_handle.empty()) {
    RenderFatal(LEPUS_CONTEXT(),
                "css fragment with specific id is not provided by this buffer");
    RETURN_UNDEFINED();
  }

  ModifyStyleSheetByIdHelper(self, entry_name,
                             static_cast<int32_t>(arg0->Number()),
                             std::move(fragment_handle.mapped()));

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(RemoveStyleSheetById) {
  auto* self = GET_TASM_POINTER();
  // parameter size = 1
  // [0] Number -> css id
  // [1] String|Undefined -> optional, entry_name

  CHECK_ARGC_GE(RemoveStyleSheetById, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, RemoveStyleSheetById);
  std::string entry_name = DEFAULT_ENTRY_NAME;
  if ((argc > 2 && LEPUS_CONTEXT()->IsVMContext()) ||
      (argc > 1 && !LEPUS_CONTEXT()->IsVMContext())) {
    CONVERT_ARG_AND_CHECK(arg1, 1, String, RemoveStyleSheetById);
    entry_name = arg1->StdString();
  }

  ModifyStyleSheetByIdHelper(self, entry_name,
                             static_cast<int32_t>(arg0->Number()), nullptr);

  RETURN_UNDEFINED();
}
/* ContextProxy API END */

RENDERER_FUNCTION_CC(IndexOf) {
  CHECK_ARGC_EQ(IndexOf, 2);
  CONVERT_ARG(obj, 0);
  CONVERT_ARG_AND_CHECK(idx, 1, Number, IndexOf);

  int index = idx->Number();
  RETURN(obj->GetProperty(index));
}

RENDERER_FUNCTION_CC(GetLength) {
  CHECK_ARGC_EQ(GetLength, 1);
  CONVERT_ARG(value, 0);
  int len = value->GetLength();
  RETURN(lepus::Value(len));
}

RENDERER_FUNCTION_CC(SetValueToMap) {
  CHECK_ARGC_EQ(SetValueToMap, 3);
  CONVERT_ARG_AND_CHECK(obj, 0, Object, SetValueToMap);
  CONVERT_ARG_AND_CHECK(key, 1, String, SetValueToMap);
  CONVERT_ARG(value, 2);
  obj->SetProperty(key->String(), *value);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(AttachPage) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ATTACH_PAGE);
  LOGI("AttachPage" << LEPUS_CONTEXT());
  CHECK_ARGC_EQ(AttachPage, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AttachPage);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, AttachPage);

  auto* self = GET_TASM_POINTER();
  RadonBase* base = reinterpret_cast<RadonBase*>(arg1->CPoint());
  if (!base->IsRadonPage()) {
    RETURN_UNDEFINED();
  }
  RadonPage* root = static_cast<RadonPage*>(base);
  self->page_proxy()->SetRadonPage(root);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(CreateVirtualNode) {
  CHECK_ARGC_GE(CreateVirtualNode, 1);
  CONVERT_ARG_AND_CHECK(name_val, 0, String, CreateVirtualNode);
  auto tag_name = name_val->String();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_VIRTUAL_NODE, "tagName",
              tag_name.str());
  RadonNodeIndexType eid = kRadonInvalidNodeIndex;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(eid_val, 1, Number, CreateVirtualNode);
    eid = static_cast<RadonNodeIndexType>(eid_val->Number());
  }
  auto* tasm = GET_TASM_POINTER();
  auto* node = new lynx::tasm::RadonNode(tasm->page_proxy(), tag_name, eid);
  node->SetTasm(tasm);
  RETURN(lepus::Value(static_cast<RadonBase*>(node)));
}

RENDERER_FUNCTION_CC(CreateVirtualPage) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_VIRTUAL_PAGE);

  // notify devtool page is updated
  EXEC_EXPR_FOR_INSPECTOR(
      GET_TASM_POINTER()->page_proxy()->element_manager()->OnDocumentUpdated());

  CHECK_ARGC_EQ(CreateVirtualPage, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, CreateVirtualPage);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, CreateVirtualPage);

  int tid = static_cast<int>(arg0->Number());
  auto* self = GET_TASM_POINTER();
  auto it = self->page_moulds().find(tid);
  DCHECK(it != self->page_moulds().end());
  PageMould* pm = it->second.get();
  auto entry = self->FindTemplateEntry(tasm::DEFAULT_ENTRY_NAME);
  if (entry) {
    self->page_proxy()->SetRemoveCSSScopeEnabled(
        entry->compile_options().enable_remove_css_scope_);
  }

  bool keep_page_data = self->page_proxy()->GetEnableSavePageData();
  RadonPage* page = new lynx::tasm::RadonPage(
      self->page_proxy(), tid, nullptr,
      self->style_sheet_manager(tasm::DEFAULT_ENTRY_NAME), pm, LEPUS_CONTEXT());
  if (page && !keep_page_data) {
    page->DeriveFromMould(pm);
  }
  page->SetTasm(self);
  page->SetGetDerivedStateFromPropsProcessor(
      self->GetProcessorWithName(REACT_PRE_PROCESS_LIFECYCLE));
  if (self->GetPageDSL() == PackageInstanceDSL::REACT) {
    page->SetDSL(PackageInstanceDSL::REACT);
    page->SetGetDerivedStateFromErrorProcessor(
        self->GetProcessorWithName(REACT_ERROR_PROCESS_LIFECYCLE));
  }
  page->SetScreenMetricsOverrider(
      self->GetProcessorWithName(SCREEN_METRICS_OVERRIDER));
  page->SetEnableSavePageData(keep_page_data);
  page->SetShouldComponentUpdateProcessor(
      self->GetProcessorWithName(REACT_SHOULD_COMPONENT_UPDATE));

  bool enable_check_data_when_update_page =
      self->page_proxy()->GetEnableCheckDataWhenUpdatePage();
  page->SetEnableCheckDataWhenUpdatePage(enable_check_data_when_update_page);

  RETURN(lepus::Value(page));
}

RENDERER_FUNCTION_CC(CreateVirtualComponent) {
  CHECK_ARGC_GE(CreateVirtualComponent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, CreateVirtualComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, CreateVirtualComponent);
  std::string component_name = "";
  if (ARGC() > 2) {
    CONVERT_ARG_AND_CHECK(arg2, 2, String, CreateVirtualComponent);
    component_name = arg2->StdString();
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_VIRTUAL_COMPONENT, "componentName",
              component_name);
  int tid = static_cast<int>(arg0->Number());
  int component_instance_id = 0;
  if (ARGC() > 4) {
    CONVERT_ARG_AND_CHECK(arg4, 4, Number, CreateVirtualComponent);
    component_instance_id = static_cast<int>(arg4->Number());
  }

  runtime::MTSRuntime* context = LEPUS_CONTEXT();
  auto* self = GET_TASM_POINTER();
  auto cm_pair = self->FindComponentMould(context->name(), component_name, tid);
  ComponentMould* mould = cm_pair.first;
  auto& entry_name = cm_pair.second;

  auto component = new RadonComponent(self->page_proxy(), tid, nullptr,
                                      self->style_sheet_manager(entry_name),
                                      mould, context, component_instance_id);
  component->SetTasm(self);
  component->SetEntryName(entry_name);
  component->SetDSL(self->GetPageConfig()->GetDSL());
  if (ARGC() > 2) {
    component->SetName(std::move(component_name));
  }
  if (ARGC() > 3) {
    CONVERT_ARG_AND_CHECK(arg3, 3, String, CreateVirtualComponent);
    component->SetPath(arg3->String());
  } else {
    component->SetPath(mould->path());
  }

  auto globalProps = self->GetGlobalProps();
  if (!globalProps.IsNil()) {
    component->UpdateGlobalProps(globalProps);
  }

  if (component->GetDSL() == PackageInstanceDSL::REACT) {
    component->SetGetDerivedStateFromErrorProcessor(
        self->GetComponentProcessorWithName(component->path().str(),
                                            REACT_ERROR_PROCESS_LIFECYCLE,
                                            LEPUS_CONTEXT()->name()));
  }

  component->SetGetDerivedStateFromPropsProcessor(
      self->GetComponentProcessorWithName(component->path().str(),
                                          REACT_PRE_PROCESS_LIFECYCLE,
                                          LEPUS_CONTEXT()->name()));

  component->SetShouldComponentUpdateProcessor(
      self->GetComponentProcessorWithName(component->path().str(),
                                          REACT_SHOULD_COMPONENT_UPDATE,
                                          LEPUS_CONTEXT()->name()));
  UpdateComponentConfig(self, component);
  auto* base = static_cast<RadonBase*>(static_cast<RadonComponent*>(component));
  RETURN(lepus::Value(base));
}

RENDERER_FUNCTION_CC(AppendChild) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, APPEND_CHILD);
  CHECK_ARGC_EQ(AppendChild, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AppendChild);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, AppendChild);

  RadonBase* parent = reinterpret_cast<RadonBase*>(arg0->CPoint());
  RadonBase* child = reinterpret_cast<RadonBase*>(arg1->CPoint());
  parent->AddChild(std::unique_ptr<RadonBase>(child));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(AppendSubTree) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, APPEND_SUB_TREE);
  CHECK_ARGC_EQ(AppendChild, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AppendSubTree);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, AppendSubTree);

  RadonBase* parent = reinterpret_cast<RadonBase*>(arg0->CPoint());
  RadonBase* sub_tree = reinterpret_cast<RadonBase*>(arg1->CPoint());
  parent->AddSubTree(std::unique_ptr<RadonBase>(sub_tree));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(CloneSubTree) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CLONE_SUB_TREE);
  CHECK_ARGC_EQ(CloneSubTree, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, CloneSubTree);

  auto* to_be_copied = reinterpret_cast<RadonBase*>(arg0->CPoint());
  auto* new_node = radon_factory::CopyRadonDiffSubTree(*to_be_copied);
  RETURN(lepus::Value(new_node));
}

RENDERER_FUNCTION_CC(SetAttributeTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_ATTRIBUTE_TO);
  CHECK_ARGC_EQ(SetAttributeTo, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetAttributeTo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetAttributeTo);
  CONVERT_ARG(arg2, 2);
  auto key = arg1->String();
  lepus::Value value = CONVERT(arg2);
  auto* base = reinterpret_cast<RadonBase*>(arg0->CPoint());
  base->SetLynxKey(key, value);
  if (base->IsRadonNode()) {
    auto* node = static_cast<RadonNode*>(base);
    node->SetDynamicAttribute(key, value);
  }
  //  TODO: Handle UpdateContextData for radon-diff
  //  constexpr char kContextPrefix[] = "context-";
  //  constexpr size_t kContextPrefixSize = 8;
  //  std::string key_str = key.Get()->c_str();
  //
  //  if (base::BeginsWith(key_str, kContextPrefix)) {
  //    size_t len = key_str.length();
  //    std::string context_key =
  //        key_str.substr(kContextPrefixSize, len - kContextPrefixSize);
  //    if (node->IsVirtualPlug()) {
  //      ((VirtualPlug*)node)->UpdateContextData(context_key, value);
  //    } else {
  //      if (!node->IsVirtualComponent()) {
  //        node = node->component();
  //      }
  //      ((VirtualComponent*)node)->UpdateContextData(context_key, value);
  //    }
  //  } else {
  //    node->SetDynamicAttribute(key, value);
  //  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetContextData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_CONTEXT_DATA);
  //  TODO: Handle SetContextData for radon-diff
  //  CHECK_ARGC_EQ(SetContextData, 3);
  //  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetContextData);
  //  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetContextData);
  //  CONVERT_ARG(arg2, 2);
  //
  //  VirtualNode* node = reinterpret_cast<VirtualNode*>(arg0->CPoint());
  //  auto key = arg1->String();
  //  lepus::Value value = CONVERT(arg2);
  //
  //  if (node->IsVirtualPlug()) {
  //    ((VirtualPlug*)node)->UpdateContextData(key, value);
  //  } else {
  //    if (!node->IsVirtualComponent()) {
  //      node = node->component();
  //    }
  //    ((VirtualComponent*)node)->UpdateContextData(key, value);
  //  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetStaticStyleTo2) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_STATIC_STYLe_TO_2);
  CHECK_ARGC_EQ(SetStaticStyleTo2, 4);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetStaticStyleTo2);
  CONVERT_ARG_AND_CHECK(arg1, 1, Number, SetStaticStyleTo2);
  CONVERT_ARG_AND_CHECK(arg2, 2, Number, SetStaticStyleTo2);
  CONVERT_ARG(arg3, 3);

  CSSPropertyID id =
      static_cast<CSSPropertyID>(static_cast<int>(arg1->Number()));
  if (CSSProperty::IsPropertyValid(id)) {
    CSSValuePattern pattern =
        static_cast<CSSValuePattern>(static_cast<int>(arg2->Number()));
    auto value = CONVERT(arg3);
    reinterpret_cast<RadonNode*>(arg0->CPoint())
        ->SetStaticInlineStyle(id, tasm::CSSValue(value, pattern));
  } else {
    LynxWarning(false, error::E_CSS_UNKNOWN_PROPERTY,
                "Unknown css id: " + std::to_string(id));
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetScriptEventTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_SCRIPT_EVENT_TO);

  DCHECK(ARGC() >= 4);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetScriptEventTo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetScriptEventTo);
  CONVERT_ARG_AND_CHECK(arg2, 2, String, SetScriptEventTo);
  CONVERT_ARG(arg3, 3);
  CONVERT_ARG(arg4, 4);

  auto type = arg1->String();
  auto name = arg2->String();

  reinterpret_cast<RadonNode*>(arg0->CPoint())
      ->SetLepusEvent(type, name, *arg3, *arg4);
  RETURN_UNDEFINED();
}

std::unique_ptr<ListComponentInfo> ComponentInfoFromContext(
    runtime::MTSRuntime* context, lepus::Value* argv, int argc) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, COMPONENT_INFO_FROM_CONTEXT);
  CONVERT_ARG(name, 1);
  CONVERT_ARG(data, 2);
  CONVERT_ARG(props, 3);
  CONVERT_ARG(ids, 4);
  CONVERT_ARG(style, 5);
  CONVERT_ARG(clazz, 6);
  CONVERT_ARG(event, 7);
  CONVERT_ARG(dataset, 8);

  lepus::Value comp_type = lepus::Value();
  if (ARGC() > 9) {
    CONVERT_ARG(arg9, 9);
    comp_type = *arg9;
  } else {
    static constexpr const char kDefault[] = "default";
    comp_type.SetString(BASE_STATIC_STRING(kDefault));
  }

  return std::make_unique<ListComponentInfo>(
      name->StdString(), context->name(), CONVERT(data), CONVERT(props),
      CONVERT(ids), CONVERT(style), CONVERT(clazz), CONVERT(event),
      CONVERT(dataset), CONVERT(&comp_type));
}

RENDERER_FUNCTION_CC(AppendListComponentInfo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, APPEND_LIST_COMPONENT_INFO);
  CHECK_ARGC_GE(AppendListComponentInfo, 9);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AppendListComponentInfo);
  auto radon_list =
      static_cast<RadonListBase*>(reinterpret_cast<RadonBase*>(arg0->CPoint()));
  ListNode* list = static_cast<ListNode*>(radon_list);

  auto info = ComponentInfoFromContext(LEPUS_CONTEXT(), argv, argc);
  list->AppendComponentInfo(std::move(info));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(CreateVirtualPlug) {
  CHECK_ARGC_EQ(CreateVirtualPlug, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, CreateVirtualPlug);
  auto tag_name = arg0->String();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_VIRTUAL_PLUG, "tagName",
              tag_name.str());
  auto* plug = new RadonPlug(tag_name, nullptr);
  RETURN(lepus::Value(static_cast<RadonBase*>(plug)));
}

RENDERER_FUNCTION_CC(CreateVirtualPlugWithComponent) {
  CHECK_ARGC_EQ(CreateVirtualPlugWithComponent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, CreateVirtualPlugWithComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, CreateVirtualPlugWithComponent);
  auto tag_name = arg0->String();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_VIRTUAL_PLUG_WITH_COMPONENT,
              "tagName", tag_name.str());
  RadonComponent* comp = reinterpret_cast<RadonComponent*>(arg1->CPoint());
  auto* plug = new RadonPlug(tag_name, nullptr);
  plug->SetComponent(comp);
  RETURN(lepus::Value(static_cast<RadonBase*>(plug)));
}

RENDERER_FUNCTION_CC(MarkComponentHasRenderer) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, MARK_COMPONENT_HAS_RENDER);
  CHECK_ARGC_EQ(MarkComponentHasRenderer, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, MarkComponentHasRenderer);
  // TODO(radon): radon diff support.
  // RadonComponent* component =
  //          reinterpret_cast<RadonComponent*>(arg0->CPoint());
  // component->MarkHasRendered();
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetStaticAttrTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_STATIC_ATTRIBUTE_TO);
  CHECK_ARGC_EQ(SetStaticAttrTo, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetStaticAttrTo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetStaticAttrTo);
  CONVERT_ARG(arg2, 2);
  auto key = arg1->String();
  auto value = CONVERT(arg2);
  auto* base = reinterpret_cast<RadonBase*>(arg0->CPoint());
  base->SetLynxKey(key, value);
  reinterpret_cast<RadonNode*>(arg0->CPoint())
      ->SetStaticAttribute(key, std::move(value));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetStyleTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_STYLE_TO);
  CHECK_ARGC_EQ(SetStyleTo, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetStyleTo);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);

  if (!arg1->IsString() && !arg1->IsNumber()) {
    RenderFatal(LEPUS_CONTEXT(), "SetStyleTo Params1 type error:%d",
                static_cast<int>(arg1->Type()));
  }

  CSSPropertyID id;
  if (arg1->IsString()) {
    id = CSSProperty::GetPropertyID(arg1->String());
  } else {
    id = static_cast<CSSPropertyID>(static_cast<int>(arg1->Number()));
  }
  if (!arg2->IsString()) {
    ElementAPIError("SetStyleTo %s Params2 type error",
                    CSSProperty::GetPropertyName(id).c_str());
    RETURN_UNDEFINED();
  }
  auto* tasm = GET_TASM_POINTER();
  auto value = arg2->String();
  if (CSSProperty::IsPropertyValid(id) && !value.empty()) {
    reinterpret_cast<RadonNode*>(arg0->CPoint())
        ->SetInlineStyle(id, std::move(value),
                         tasm->GetPageConfig()->GetCSSParserConfigs());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetDynamicStyleTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_DYNAMIC_STYLE_TO);
  CHECK_ARGC_EQ(SetDynamicStyleTo, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetDynamicStyleTo);
  CONVERT_ARG(arg1, 1);

  if (!arg1->IsString()) {
    RETURN_UNDEFINED();
  }
  auto style_value = arg1->ToString();
  auto splits = base::SplitStringByCharsOrderly<':', ';'>(style_value);
  auto* tasm = GET_TASM_POINTER();

  // Preview style pairs and calculate inline style map capacity.
  struct PredecodePair {
    CSSPropertyID id;
    std::string value;

    struct TraitID {
      static inline CSSPropertyID GetPropertyID(const PredecodePair& input) {
        return input.id;
      }
    };
  };
  size_t valid_count = 0;
  const auto count = splits.size() / 2;
  PredecodePair decode_values[count];
  for (size_t i = 0; i < count; ++i) {
    auto& pair = decode_values[valid_count];
    pair.id = CSSProperty::GetPropertyID(base::TrimString(splits[i * 2]));
    if (CSSProperty::IsPropertyValid(pair.id)) {
      pair.value = base::TrimString(splits[i * 2 + 1]);
      if (pair.value.length() > 0) {
        valid_count++;
      }
    }
  }

  auto radon_node = reinterpret_cast<RadonNode*>(arg0->CPoint());
  radon_node->PresetInlineStyleMapCapacity(
      CSSProperty::GetTotalParsedStyleCountFromArray(decode_values,
                                                     valid_count));
  const auto& parser_configs = tasm->GetPageConfig()->GetCSSParserConfigs();
  for (size_t i = 0; i < valid_count; ++i) {
    radon_node->SetInlineStyle(decode_values[i].id,
                               base::String(std::move(decode_values[i].value)),
                               parser_configs);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetStaticStyleTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_STATIC_STYLE_TO);
  CHECK_ARGC_EQ(SetStaticStyleTo, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetStaticStyleTo);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  if (!arg2->IsString()) {
    RETURN_UNDEFINED();
  }
  CSSPropertyID id;
  if (arg1->IsString()) {
    id = CSSProperty::GetPropertyID(arg1->String());
  } else {
    id = static_cast<CSSPropertyID>(static_cast<int>(arg1->Number()));
  }
  auto value = arg2->String();
  auto* tasm = GET_TASM_POINTER();
  if (CSSProperty::IsPropertyValid(id) && !value.empty()) {
    reinterpret_cast<RadonNode*>(arg0->CPoint())
        ->SetStaticInlineStyle(id, std::move(value),
                               tasm->GetPageConfig()->GetCSSParserConfigs());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetDataSetTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_DATA_SET_TO);
  CHECK_ARGC_EQ(SetDataSetTo, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetDataSetTo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetDataSetTo);
  CONVERT_ARG(arg2, 2);

  auto key = arg1->String();
  auto value = CONVERT(arg2);
  reinterpret_cast<RadonNode*>(arg0->CPoint())->SetDataSet(key, value);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetStaticEventTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_STATIC_EVENT_TO);
  CHECK_ARGC_EQ(SetStaticEventTo, 4);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetStaticEventTo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetStaticEventTo);
  CONVERT_ARG_AND_CHECK(arg2, 2, String, SetStaticEventTo);
  CONVERT_ARG_AND_CHECK(arg3, 3, String, SetStaticEventTo);

  auto type = arg1->String();
  auto name = arg2->String();
  auto value = arg3->String();
  reinterpret_cast<RadonNode*>(arg0->CPoint())
      ->SetStaticEvent(type, name, value);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetClassTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_CLASS_TO);
  CHECK_ARGC_EQ(SetClassTo, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetClassTo);
  CONVERT_ARG(arg1, 1);
  if (!arg1->IsString()) {
    RETURN_UNDEFINED();
  }

  auto clazz = arg1->String();
  if (clazz.empty()) RETURN_UNDEFINED();

  auto* radon_node = reinterpret_cast<RadonNode*>(arg0->CPoint());

  // Split and trimmed
  base::SplitString(clazz.str(), ' ', true,
                    [radon_node](const char* s, size_t length, int index) {
                      radon_node->SetClass(base::String(s, length));
                      return true;
                    });

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetStaticClassTo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_STATIC_CLASS_TO);
  CHECK_ARGC_EQ(SetStaticClassTo, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetStaticClassTo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetStaticClassTo);

  auto clazz = arg1->String();
  if (!clazz.empty()) {
    reinterpret_cast<RadonNode*>(arg0->CPoint())->SetStaticClass(clazz);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetId) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_ID);
  CHECK_ARGC_EQ(SetId, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetId);
  CONVERT_ARG(arg1, 1);

  // if arg1 is not a String, it will return empty string
  auto id = arg1->String();
  if (!id.empty()) {
    reinterpret_cast<RadonNode*>(arg0->CPoint())->SetIdSelector(id);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(UpdateComponentInfo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, RADON_DIFF_UPDATE_COMPONENT_INFO);
  CHECK_ARGC_EQ(UpdateComponentInfo, 4);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, UpdateComponentInfo);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, UpdateComponentInfo);
  // CONVERT_ARG_AND_CHECK(arg2, 2, Array, UpdateComponentInfo);
  CONVERT_ARG(arg2, 2);
  CONVERT_ARG_AND_CHECK(arg3, 3, String, UpdateComponentInfo);
  auto* component_info_storage = GetRadonComponent(LEPUS_CONTEXT(), arg0);
  lepus::Value slot1 = DCONVERT(arg2);
  lepus::Value slot2 = DCONVERT(arg3);
  if (!slot1.IsArrayOrJSArray()) {
    RenderFatal(LEPUS_CONTEXT(), "UpdateComponentInfo: arg2 should be array");
  }

  if (component_info_storage) {
    auto key = arg1->String();
    component_info_storage->GetComponentInfoMap(LEPUS_CONTEXT()->name())
        .SetProperty(key, slot1);
    component_info_storage->GetComponentPathMap(LEPUS_CONTEXT()->name())
        .SetProperty(key, slot2);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(GetComponentInfo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, GET_COMPONENT_INFO);
  CHECK_ARGC_EQ(GetComponentInfo, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, GetComponentInfo);
  auto* component_info_storage = GetRadonComponent(LEPUS_CONTEXT(), arg0);
  if (!component_info_storage) {
    RETURN_UNDEFINED();
  }
  lepus::Value ret(
      component_info_storage->GetComponentInfoMap(LEPUS_CONTEXT()->name()));
  RETURN(ret);
}

RENDERER_FUNCTION_CC(CreateSlot) {
  CHECK_ARGC_EQ(CreateSlot, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, CreateSlot);

  auto tag_name = arg0->String();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_SLOT, "SlotName", tag_name.str());
  auto* slot = new RadonSlot(tag_name);
  RETURN(lepus::Value(slot));
}

RENDERER_FUNCTION_CC(SetProp) {
  CHECK_ARGC_EQ(SetProp, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetProp);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetProp);
  CONVERT_ARG(arg2, 2);

  base::String key = arg1->String();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_PROP, "key", key.c_str());
  auto* component = GetRadonComponent(LEPUS_CONTEXT(), arg0);
  if (!component) {
    RETURN_UNDEFINED();
  }
  auto* tasm = GET_TASM_POINTER();
  // lynx-key and removeComponentElement shouldn't be a property.
  // So if lynx-key has been setted successfully, we shouldn't SetProperties
  // then.
  if (!component->SetSpecialComponentAttribute(key, *arg2)) {
    component->SetProperties(key, *arg2,
                             tasm->GetPageConfig()->GetStrictPropType());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_DATA);
  CHECK_ARGC_EQ(SetData, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetData);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, SetData);
  CONVERT_ARG(arg2, 2);
  auto* component = GetRadonComponent(LEPUS_CONTEXT(), arg0);
  if (component) {
    component->SetData(arg1->String(), *arg2);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(AppendVirtualPlugToComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, APPEND_VIRTUAL_PLUG_TO_COMPONENT);
  CHECK_ARGC_EQ(AppendVirtualPlugToComponent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AppendVirtualPlugToComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, AppendVirtualPlugToComponent);
  auto* base = reinterpret_cast<RadonBase*>(arg0->CPoint());
  auto* component = static_cast<RadonComponent*>(base);
  base = reinterpret_cast<RadonBase*>(arg1->CPoint());
  auto* plug = static_cast<RadonPlug*>(base);
  plug->radon_component_ = component;
  component->AddRadonPlug(plug->plug_name(), std::unique_ptr<RadonBase>{plug});
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(AddVirtualPlugToComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ADD_VIRTUAL_PLUG_TO_COMPONENT);
  CHECK_ARGC_EQ(AddVirtualPlugToComponent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AddVirtualPlugToComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, AddVirtualPlugToComponent);

  auto* base = reinterpret_cast<RadonBase*>(arg0->CPoint());
  auto* component = static_cast<RadonComponent*>(base);
  base = reinterpret_cast<RadonBase*>(arg1->CPoint());
  auto* plug = static_cast<RadonPlug*>(base);
  plug->SetAttachedComponent(component);
  component->AddRadonPlug(plug->plug_name(), std::unique_ptr<RadonBase>{plug});
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(AddFallbackToDynamicComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ADD_FALLBACK_TO_DYNAMIC_COMPONENT);
  CHECK_ARGC_EQ(AddFallbackToDynamicComponent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, AddFallbackToDynamicComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, AddFallbackToDynamicComponent);

  auto* base = reinterpret_cast<RadonBase*>(arg0->CPoint());
  auto* component = static_cast<RadonLazyComponent*>(base);
  base = reinterpret_cast<RadonBase*>(arg1->CPoint());
  auto* plug = static_cast<RadonPlug*>(base);
  plug->SetAttachedComponent(component);
  component->AddFallback(std::unique_ptr<RadonPlug>{plug});
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(GetComponentData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, GET_COMPONENT_DATA);
  CHECK_ARGC_EQ(GetComponentData, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, GetComponentData);
  auto* component = GetRadonComponent(LEPUS_CONTEXT(), arg0);
  if (component) {
    RETURN(lepus::Value(component->GetData()));
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(GetComponentProps) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, GET_COMPONENT_PROPS);
  CHECK_ARGC_EQ(GetComponentProps, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, GetComponentProps);
  auto* component = GetRadonComponent(LEPUS_CONTEXT(), arg0);
  if (component) {
    RETURN(lepus::Value(component->GetProperties()));
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(GetComponentContextData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, GET_COMPONENT_CONTEXT_DATA);
  CHECK_ARGC_EQ(GetComponentContextData, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, GetComponentContextData);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, GetComponentContextData);
  // TODO: Handle GetComponentContextData

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(CreateComponentByName) {
  CHECK_ARGC_EQ(CreateComponentByName, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, CreateComponentByName);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, CreateComponentByName);
  CONVERT_ARG_AND_CHECK(arg2, 2, Number, CreateComponentByName);
  const std::string& component_name = arg0->StdString();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_COMPONENT_BY_NAME, "componentName",
              component_name);
  int component_instance_id = static_cast<int>(arg2->Number());
  runtime::MTSRuntime* context = LEPUS_CONTEXT();
  auto* self = GET_TASM_POINTER();
  auto iter = self->FindEntry(context->name())
                  ->component_name_to_id()
                  .find(component_name);
  DCHECK(iter !=
         self->FindEntry(context->name())->component_name_to_id().end());
  int tid = iter->second;

  auto cm_pair = self->FindComponentMould(context->name(), component_name, tid);
  ComponentMould* mould = cm_pair.first;
  auto& entry_name = cm_pair.second;

  auto component = new RadonComponent(self->page_proxy(), tid, nullptr,
                                      self->style_sheet_manager(entry_name),
                                      mould, context, component_instance_id);
  component->SetTasm(self);
  component->SetEntryName(entry_name);
  component->SetDSL(self->GetPageConfig()->GetDSL());
  component->SetName(arg0->String());
  component->SetPath(mould->path());

  auto globalProps = self->GetGlobalProps();
  if (!globalProps.IsNil()) {
    component->UpdateGlobalProps(globalProps);
  }

  if (component->GetDSL() == PackageInstanceDSL::REACT) {
    component->SetGetDerivedStateFromErrorProcessor(
        self->GetComponentProcessorWithName(component->path().str(),
                                            REACT_ERROR_PROCESS_LIFECYCLE,
                                            LEPUS_CONTEXT()->name()));
  }

  component->SetGetDerivedStateFromPropsProcessor(
      self->GetComponentProcessorWithName(component->path().str(),
                                          REACT_PRE_PROCESS_LIFECYCLE,
                                          LEPUS_CONTEXT()->name()));
  component->SetShouldComponentUpdateProcessor(
      self->GetComponentProcessorWithName(component->path().str(),
                                          REACT_SHOULD_COMPONENT_UPDATE,
                                          LEPUS_CONTEXT()->name()));

  UpdateComponentConfig(self, component);
  auto* base = static_cast<RadonBase*>(static_cast<RadonComponent*>(component));
  RETURN(lepus::Value(base));
}

RENDERER_FUNCTION_CC(CreateDynamicVirtualComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_DYNAMIC_VIRTUAL_COMPONENT);
  // Get Params
  CHECK_ARGC_GE(CreateDynamicVirtualComponent, 4);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, CreateDynamicVirtualComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, CreateDynamicVirtualComponent);
  CONVERT_ARG(arg2, 2);
  CONVERT_ARG_AND_CHECK(arg3, 3, Number, CreateDynamicVirtualComponent);

  int component_instance_id = static_cast<int>(arg3->Number());
  int tid = static_cast<int>(arg0->Number());
  auto* self = GET_TASM_POINTER();
  runtime::MTSRuntime* context = LEPUS_CONTEXT();

  std::unique_ptr<RadonLazyComponent> comp = nullptr;
  std::shared_ptr<TemplateEntry> entry = nullptr;

  if (arg2->IsUndefined()) {
    // arg2 is undefined, means that, it is a js component, its entry name will
    // be determined by js.
    comp = std::make_unique<RadonLazyComponent>(self, "", self->page_proxy(),
                                                tid, component_instance_id);
    comp->MarkJSComponent();
  } else if (arg2->IsString()) {
    auto entry_name = arg2->String();
    const auto& url = self->GetTargetUrl(context->name(), entry_name.str());
    if (!url.empty()) {
      comp = std::make_unique<RadonLazyComponent>(self, url, self->page_proxy(),
                                                  tid, component_instance_id);
      comp->SetName(std::move(entry_name));
      entry = self->RequireTemplateEntry(comp.get(), url);
    }
  }

  if (!comp) {
    ElementAPIError(
        "The \"is\" property of dynamic component must be a "
        "non-empty string or undefined.");
    RETURN_UNDEFINED()
  }

  comp->SetDSL(self->GetPageConfig()->GetDSL());

  if (entry != nullptr) {
    auto cm_it = entry->lazy_bundle_moulds().find(0);
    if (cm_it != entry->lazy_bundle_moulds().end()) {
      DynamicComponentMould* cm = cm_it->second.get();
      auto context = entry->GetVm().get();
      comp->InitLazyComponent(nullptr, entry->GetStyleSheetManager(), cm,
                              context);
      comp->SetGlobalProps(self->GetGlobalProps());
      comp->SetPath(cm->path());
      if (comp->GetDSL() == PackageInstanceDSL::REACT) {
        comp->SetGetDerivedStateFromErrorProcessor(
            self->GetComponentProcessorWithName(comp->path().str(),
                                                REACT_ERROR_PROCESS_LIFECYCLE,
                                                context->name()));
      }

      comp->SetGetDerivedStateFromPropsProcessor(
          self->GetComponentProcessorWithName(comp->path().str(),
                                              REACT_PRE_PROCESS_LIFECYCLE,
                                              context->name()));
      comp->SetShouldComponentUpdateProcessor(
          self->GetComponentProcessorWithName(comp->path().str(),
                                              REACT_SHOULD_COMPONENT_UPDATE,
                                              context->name()));
    } else {
      // something wrong with dynamic component template.js, maybe
      // engineVersion has not been setted.
      ElementAPIError(
          "CreateDynamicVirtualComponent Failed, loadComponent Failed.");
      RETURN_UNDEFINED();
    }
  }

  comp->SetTasm(self);
  auto* base = static_cast<RadonBase*>(comp.release());
  RETURN(lepus::Value(base));
}

RENDERER_FUNCTION_CC(ProcessComponentData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, PROCESS_COMPONENT_DATA);
  CHECK_ARGC_EQ(ProcessComponentData, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, ProcessComponentData);
  RadonComponent* component = reinterpret_cast<RadonComponent*>(arg0->CPoint());
  component->PreRenderForRadonComponent();
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetEventTo) {
  // TODO
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(RenderDynamicComponent) {
  CONVERT_ARG(arg0, 0);
  // arg0 must be a non-empty string
  if (!arg0->IsString()) {
    RETURN_UNDEFINED()
  }

  const auto& arg0_str = arg0->StdString();
  if (arg0_str.empty()) {
    RETURN_UNDEFINED();
  }

  const std::string& entry_name = arg0_str;

  CONVERT_ARG_AND_CHECK(arg2, 2, CPointer, RenderDynamicComponent);
  RadonLazyComponent* component = static_cast<RadonLazyComponent*>(
      reinterpret_cast<RadonBase*>(arg2->CPoint()));

  TRACE_EVENT(LYNX_TRACE_CATEGORY, LAZY_BUNDLE_RENDER_ENTRANCE,
              [entry_name](lynx::perfetto::EventContext ctx) {
                auto* debug = ctx.event()->add_debug_annotations();
                debug->set_name("entry_name");
                debug->set_string_value(entry_name);
              });

  if (component->IsEmpty()) {
    // For radon diff, component may be empty,
    // that means target context has not been load,
    // check this case before rendering
    RETURN_UNDEFINED()
  }

  CHECK_ARGC_EQ(RenderDynamicComponent, 6);

  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, RenderDynamicComponent);
  CONVERT_ARG(arg3, 3);
  CONVERT_ARG(arg4, 4);
  CONVERT_ARG(arg5, 5);

  auto* self = GET_TASM_POINTER();

  runtime::MTSRuntime* context = LEPUS_CONTEXT();
  std::string url = self->GetTargetUrl(context->name(), entry_name);
  runtime::MTSRuntime* target_context = self->GetLepusContext(url).get();
  BASE_STATIC_STRING_DECL(kRenderEntranceDynamicComponent,
                          "$renderEntranceDynamicComponent");
  if (target_context->IsVMContext()) {
    // arg2: a C pointer wrapped by lepusng value
    // arg3: component data previously fetched by GetComponentData and is a
    //    lepus ref. Here it is a pure lepus::Dictionary.
    // arg4: ditto
    // arg5: a lepusng bool
    target_context->Call(kRenderEntranceDynamicComponent, arg2->ToLepusValue(),
                         *arg3, *arg4, arg5->ToLepusValue());
  } else {
    target_context->Call(kRenderEntranceDynamicComponent, *arg2, *arg3, *arg4,
                         *arg5);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(RegisterDataProcessor) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, REGISTER_DATA_PROCESSOR);
  DCHECK(ARGC() >= 2);
  DCHECK(ARGC() <= 4);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, RegisterDataProcessor);
  CONVERT_ARG_AND_CHECK(arg1, 1, Callable, RegisterDataProcessor);

  auto* self = GET_TASM_POINTER();
  if (ARGC() == 2) {
    // Default preprocessor
    self->SetDefaultProcessor(*arg1);
  } else if (ARGC() == 3) {
    CONVERT_ARG_AND_CHECK(arg2, 2, String, RegisterDataProcessor);
    self->SetProcessorWithName(*arg1, arg2->StdString());
  } else if (ARGC() == 4) {  // component 'getDerived'
    CONVERT_ARG_AND_CHECK(arg2, 2, String, RegisterDataProcessor);
    CONVERT_ARG_AND_CHECK(arg3, 3, String, RegisterDataProcessor);
    const auto& name = arg2->StdString();
    const auto& component_path = arg3->StdString();
    self->SetComponentProcessorWithName(*arg1, name, component_path,
                                        LEPUS_CONTEXT()->name());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(AddEventListener) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ADD_EVENT_LISTENER);
  DCHECK(ARGC() == 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, AddEventListener);
  CONVERT_ARG_AND_CHECK(arg1, 1, Callable, AddEventListener);
  auto* tasm = GET_TASM_POINTER();
  tasm->SetLepusEventListener(arg0->StdString(), *arg1);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ReFlushPage) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, RE_FLUSH_PAGE);
  auto* tasm = GET_TASM_POINTER();
  tasm->ReFlushPage();
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_COMPONENT);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, SetComponent);
  CONVERT_ARG_AND_CHECK(arg1, 1, CPointer, SetComponent);

  auto* node =
      static_cast<RadonNode*>(reinterpret_cast<RadonBase*>(arg0->CPoint()));
  auto* component = static_cast<RadonComponent*>(
      reinterpret_cast<RadonBase*>(arg1->CPoint()));

  if (node != nullptr && component != nullptr) {
    node->SetComponent(component);
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(RegisterElementWorklet) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, REGISTER_ELEMENT_WORKLET);
  // parameter size = 3
  // [0]  worklet Instance -> JSValue
  // [1]  worklet Module Name -> String
  // [2]  component Reference -> CPointer
  DCHECK(ARGC() >= 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, RegisterElementWorklet);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, RegisterElementWorklet);
  CONVERT_ARG_AND_CHECK(arg2, 2, CPointer, RegisterElementWorklet);

  auto* base = reinterpret_cast<RadonBase*>(arg2->CPoint());
  auto* component = static_cast<RadonComponent*>(base);
  component->InsertWorklet(arg1->StdString(), *arg0);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(CreateVirtualListNode) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_VIRTUAL_LIST_NODE);
  CHECK_ARGC_EQ(CreateVirtualListNode, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, CreateVirtualListNode);
  CONVERT_ARG_AND_CHECK(arg1, 1, Number, CreateVirtualListNode);
  auto* self = GET_TASM_POINTER();
  runtime::MTSRuntime* context = LEPUS_CONTEXT();
  uint32_t eid = static_cast<uint32_t>(arg1->Number());
  auto page_proxy = self->page_proxy();
  auto& manager = page_proxy->element_manager();
  if (manager->GetListNewArchitecture() ||
      manager->GetEnableNativeListFromShell() ||
      manager->GetEnableNativeListFromPageConfig()) {
    auto* list = new RadonDiffListNode2(context, page_proxy, self, eid);
    RETURN(lepus::Value(static_cast<RadonBase*>(list)));
  } else {
    auto* list = new RadonDiffListNode(context, page_proxy, self, eid);
    RETURN(lepus::Value(static_cast<RadonBase*>(list)));
  }
}

RENDERER_FUNCTION_CC(ThemedTranslation) {
  lepus::Value val =
      InnerTranslateResourceForTheme(LEPUS_MTS_CONTEXT(), argv, argc, nullptr);
  RETURN(val);
}

RENDERER_FUNCTION_CC(ThemedTranslationLegacy) {
  // FIXME: this function if to solve old version lynx had some mistaken when
  // register _sysTheme and _GetLazyLoadCount, if remove this function some
  // template compile with old version cli may not be able to use the theme
  // function
  // clang-format on
  CHECK_ARGC_GE(GetLazyLoadCount, 2);
  CONVERT_ARG(arg1, 1);
  if (arg1->IsString()) {
    return ThemedTranslation(LEPUS_MTS_CONTEXT(), argv, argc);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ThemedLanguageTranslation) {
  lepus::Value val = InnerTranslateResourceForTheme(LEPUS_MTS_CONTEXT(), argv,
                                                    argc, "language");
  RETURN(lepus::Value(val));
}

RENDERER_FUNCTION_CC(I18nResourceTranslation) {
  CHECK_ARGC_EQ(I18nResourceTranslation, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, I18nResourceTranslation);
  auto* self = GET_TASM_POINTER();
  BASE_STATIC_STRING_DECL(kLocale, "locale");
  BASE_STATIC_STRING_DECL(kChannel, "channel");
  BASE_STATIC_STRING_DECL(kFallbackUrl, "fallback_url");
  lepus::Value locale = arg0->GetProperty(kLocale);
  lepus::Value channel = arg0->GetProperty(kChannel);
  lepus::Value fallback_url = arg0->GetProperty(kFallbackUrl);
  RETURN(self->GetI18nResources(locale, channel, fallback_url));
}

RENDERER_FUNCTION_CC(GetGlobalProps) {
  auto* self = GET_TASM_POINTER();
  auto global_props = self->GetGlobalProps();
  RETURN(global_props);
}

RENDERER_FUNCTION_CC(GetSystemInfo) {
  RETURN(GetSystemInfoFromTasm(GET_TASM_POINTER()));
}

RENDERER_FUNCTION_CC(HandleExceptionInLepus) {
  CHECK_ARGC_EQ(HandleExceptionInLepus, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, CPointer, HandleExceptionInLepus);
  CONVERT_ARG_AND_CHECK(arg1, 1, Object, HandleExceptionInLepus);
  BASE_STATIC_STRING_DECL(kMessage, "message");
  lepus::Value msg = arg1->GetProperty(kMessage);
  LOGE("HandleExceptionInLepus: " << msg);
  auto* component = reinterpret_cast<RadonComponent*>(arg0->CPoint());
  auto* errorComponent =
      static_cast<RadonComponent*>(component->GetErrorBoundary());
  if (errorComponent != nullptr) {
    errorComponent->SetRenderError(*arg1);
  }
  RETURN_UNDEFINED();
}

// attach optimize information for i18n resource
RENDERER_FUNCTION_CC(FilterI18nResource) {
  CHECK_ARGC_EQ(FilterI18nResource, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, FilterI18nResource);
  auto* self = GET_TASM_POINTER();
  BASE_STATIC_STRING_DECL(kChannel, "channel");
  BASE_STATIC_STRING_DECL(kLocale, "locale");
  BASE_STATIC_STRING_DECL(kReserveKeys, "reserveKeys");
  lepus::Value channel = arg0->GetProperty(kChannel);
  lepus::Value locale = arg0->GetProperty(kLocale);
  lepus::Value reserve_keys = arg0->GetProperty(kReserveKeys);
  self->FilterI18nResource(channel, locale, reserve_keys);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(MarkPageElement) {
  CHECK_ARGC_EQ(MarkPageElement, 0);
  LOGI("MarkPageElement");
  auto* self = GET_TASM_POINTER();
  self->page_proxy()->SetPageElementEnabled(true);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SendGlobalEvent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SEND_GLOBAL_EVENT);
  auto* tasm = GET_TASM_POINTER();
  CHECK_ARGC_EQ(SendGlobalEvent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, SendGlobalEvent);
  lepus::Value* arg1 = argv + 1;
  tasm->SendGlobalEvent(arg0->StdString(), *arg1);
  RETURN_UNDEFINED();
}

/* Element API BEGIN */
RENDERER_FUNCTION_CC(FiberCreateElement) {
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, FIBER_CREATE_ELEMENT);
  // parameter size >= 2
  // [0] String -> element's tag
  // [1] Number -> parent component/page's unique id
  // [2] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateElement, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, String, FiberCreateElement);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberCreateElement);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();
  auto element = manager->CreateFiberNode(arg0->String());
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg1->Number()));
  uint32_t node_index = 0;
  if (argc > 2) {
    CONVERT_ARG(arg2, 2);
    const auto& nid = arg2->GetProperty(BASE_STATIC_STRING(kNodeIndex));
    if (nid.IsNumber()) {
      node_index = nid.Number();
      element->SetNodeIndex(node_index);
    }
  }
  ON_NODE_CREATE(element);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY, "nodeIndex", node_index);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreatePage) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_PAGE);

  // notify devtool page is updated.
  EXEC_EXPR_FOR_INSPECTOR(
      GET_TASM_POINTER()->page_proxy()->element_manager()->OnDocumentUpdated());

  // parameter size >= 2
  // [0] String -> componentID
  // [1] Number -> component/page's css fragment id
  // [2] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreatePage, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, String, FiberCreatePage);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberCreatePage);

  auto* self = GET_TASM_POINTER();
  auto& manager = self->page_proxy()->element_manager();
  auto page = manager->CreateFiberPage(arg0->String(),
                                       static_cast<int32_t>(arg1->Number()));
  page->set_style_sheet_manager(
      self->style_sheet_manager(tasm::DEFAULT_ENTRY_NAME));

  ON_NODE_CREATE(page);
  ON_NODE_ADDED(page);
  RETURN(lepus::Value(std::move(page)));
}

// __GetPageElement does not require any parameters and returns the current
// PageElement. If there is no PageElement, it returns null.
RENDERER_FUNCTION_CC(FiberGetPageElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_PAGE_ELEMENT);
  auto* self = GET_TASM_POINTER();
  auto& manager = self->page_proxy()->element_manager();

  auto* root = manager->GetPageElement();
  if (root == nullptr) {
    RETURN_UNDEFINED();
  }
  RETURN(lepus::Value(fml::RefPtr<PageElement>(manager->GetPageElement())));
}

RENDERER_FUNCTION_CC(FiberCreateComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_COMPONENT);
  // parameter size >= 6
  // [0] Number -> parent component/page's unique id
  // [1] String -> self's componentID
  // [2] Number -> component/page's css fragment id
  // [3] String -> entry name
  // [4] String -> component name
  // [5] String -> component path
  // [6] Object -> component config, not used now
  // [7] Object|Undefined -> optional element info
  CHECK_ARGC_GE(FiberCreateComponent, 6);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateComponent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberCreateComponent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number, FiberCreateComponent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg3, 3, String, FiberCreateComponent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg4, 4, String, FiberCreateComponent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg5, 5, String, FiberCreateComponent);
  auto* self = GET_TASM_POINTER();
  auto& manager = self->page_proxy()->element_manager();
  const auto& parent_component_unique_id = static_cast<int64_t>(arg0->Number());
  auto component_id = arg1->String();
  auto css_id = static_cast<int32_t>(arg2->Number());
  const auto& entry_name = arg3->StdString();
  auto name = arg4->String();
  auto path = arg5->String();

  const std::string& entry_name_str =
      entry_name.empty() ? tasm::DEFAULT_ENTRY_NAME : entry_name;

  auto component_element = manager->CreateFiberComponent(
      component_id, css_id, base::String(entry_name_str), name, path);
  component_element->SetParentComponentUniqueIdForFiber(
      parent_component_unique_id);
  component_element->set_style_sheet_manager(
      self->style_sheet_manager(entry_name_str));

  if (argc >= 7) {
    CONVERT_ARG(arg6, 6);
    if (arg6->IsObject()) {
      if (arg6->GetProperty(BASE_STATIC_STRING(kRemoveComponentElement))
              .IsTrue()) {
        component_element->MarkAsWrapperComponent();
      }
      // TODO(zhouzhitao): Currently, the Component Element is non-standard, and
      // in fact, TTML is given a non-standard behavior based on this
      // non-standard Component Element. In the future, the Component Element is
      // expected to be gradually deprecated, and TTML should also migrate to
      // the standard API. Therefore, for now, this logic will not be added to
      // SetConfig; the standard behavior should be a combination of the two
      // PAPIs.
      if (arg6->GetProperty(BASE_STATIC_STRING(kIsAsyncFlushRoot)).IsTrue()) {
        component_element->MarkAsyncFlushRoot(true);
      }
      component_element->SetConfig(arg6->ToLepusValue());
    }
  }

  if (argc >= 8) {
    CONVERT_ARG(arg7, 7);
    if (arg7->IsObject()) {
      const auto& nid = arg7->GetProperty(BASE_STATIC_STRING(kNodeIndex));
      if (nid.IsNumber()) {
        component_element->SetNodeIndex(nid.Number());
      }
    }
  }

  ON_NODE_CREATE(component_element);
  RETURN(lepus::Value(std::move(component_element)));
}

RENDERER_FUNCTION_CC(FiberCreateView) {
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, FIBER_CREATE_VIEW);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateView, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateView);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  auto element = manager->CreateFiberView();
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  uint32_t node_index = 0;
  if (argc > 1) {
    CONVERT_ARG(arg1, 1);
    const auto& nid = arg1->GetProperty(BASE_STATIC_STRING(kNodeIndex));
    if (nid.IsNumber()) {
      node_index = nid.Number();
      element->SetNodeIndex(node_index);
    }
  }
  ON_NODE_CREATE(element);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY, "nodeIndex", node_index);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateCompose) {
  // Use a scoped trace event so every early-return validation path stays
  // balanced; the create notification carries no extra end-time arguments.
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_COMPOSE);
  CHECK_ARGC_GE(FiberCreateCompose, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateCompose);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberCreateCompose);

  ComposeElementKind kind;
  if (!ParseComposeElementKind(*arg1, "FiberCreateCompose", &kind)) {
    RETURN_UNDEFINED();
  }
  // Custom elements supply their tag as argument 2. Existing built-in calls
  // continue to use only the parent id and kind.
  base::String tag;
  if (kind == ComposeElementKind::kCustom) {
    if (argc < 3) {
      ElementAPIError("FiberCreateCompose Custom requires a tag");
      RETURN_UNDEFINED();
    }
    CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, String, FiberCreateCompose);
    tag = arg2->String();
    if (tag.empty()) {
      ElementAPIError("FiberCreateCompose Custom tag should not be empty");
      RETURN_UNDEFINED();
    }
  }
  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();
  auto handle = fml::AdoptRef<ComposeElementHandle>(
      new ComposeElementHandle(manager.get(), kind, tag, GET_TASM_POINTER()));
  auto content_element = handle->content_element();
  content_element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));
  ON_NODE_CREATE(content_element);
  RETURN(lepus::Value(std::move(handle)));
}

RENDERER_FUNCTION_CC(FiberMeasureTextElement) {
  if (argc != 5) {
    ElementAPIError("__MeasureTextElement requires five arguments");
    RETURN_UNDEFINED();
  }
  // Never cast an arbitrary RefCounted value to a Compose handle.
  if (!argv[0].IsRefCounted() || argv[0].RefCounted()->GetRefType() !=
                                     lepus::RefType::kComposeElementHandle) {
    ElementAPIError("__MeasureTextElement requires a ComposeElementRef");
    RETURN_UNDEFINED();
  }
  for (size_t i = 1; i < 5; ++i) {
    if (!argv[i].IsNumber()) {
      ElementAPIError("__MeasureTextElement constraints must be numbers");
      RETURN_UNDEFINED();
    }
  }
  auto handle =
      fml::static_ref_ptr_cast<ComposeElementHandle>(argv[0].RefCounted());
  const char* error = nullptr;
  auto result = handle->MeasureText(
      GET_TASM_POINTER()->page_proxy()->element_manager().get(),
      argv[1].Number(), argv[2].Number(), argv[3].Number(), argv[4].Number(),
      &error);
  if (!result) {
    ElementAPIError("__MeasureTextElement: %s", error);
    RETURN_UNDEFINED();
  }
  BASE_STATIC_STRING_DECL(kBaseline, "baseline");
  lepus::Value snapshot(lepus::Dictionary::Create());
  snapshot.SetProperty(BASE_STATIC_STRING(kWidth),
                       lepus::Value(result->width_));
  snapshot.SetProperty(BASE_STATIC_STRING(kHeight),
                       lepus::Value(result->height_));
  snapshot.SetProperty(kBaseline, lepus::Value(result->baseline_));
  RETURN(snapshot);
}

RENDERER_FUNCTION_CC(FiberCreateList) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_LIST);
  // parameter size >= 3
  // [0] Number -> parent component/page's unique id
  // [1] Function -> componentAtIndex callback
  // [2] Function -> enqueueComponent callback
  // [3] Object|Undefined -> optional info, not used now
  // [4] Function -> componentAtIndexes callback
  CHECK_ARGC_GE(FiberCreateList, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(parent_component_unique_id, 0, Number,
                                        FiberCreateList);
  CONVERT_ARG(component_at_index, 1);
  CONVERT_ARG(enqueue_component, 2);

  BASE_STATIC_STRING_DECL(kTag, "tag");

  static constexpr const char kList[] = "list";
  base::String tag = BASE_STATIC_STRING(kList);

  if (argc > 3) {
    CONVERT_ARG(arg3, 3);
    const auto& custom_tag = arg3->GetProperty(kTag);
    if (custom_tag.IsString()) {
      tag = custom_tag.String();
    }
  }

  lepus::Value component_at_indexes;
  if (argc > 4) {
    CONVERT_ARG(arg4, 4);
    component_at_indexes = *arg4;
  }

  auto* self = GET_TASM_POINTER();
  auto& manager = self->page_proxy()->element_manager();
  auto element = manager->CreateFiberList(
      self, tag, *component_at_index, *enqueue_component, component_at_indexes);
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(parent_component_unique_id->Number()));

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateScrollView) {
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, FIBER_CREATE_SCROLL_VIEW);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateScrollView, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateScrollView);

  BASE_STATIC_STRING_DECL(kTag, "tag");

  static constexpr const char kScrollView[] = "scroll-view";
  base::String tag = BASE_STATIC_STRING(kScrollView);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  uint32_t node_index = kInvalidNodeIndex;
  if (argc > 1) {
    CONVERT_ARG(arg1, 1);
    const auto& custom_tag = arg1->GetProperty(kTag);
    if (custom_tag.IsString()) {
      tag = custom_tag.String();
    }
    const auto& nid = arg1->GetProperty(BASE_STATIC_STRING(kNodeIndex));
    if (nid.IsNumber()) {
      node_index = nid.Number();
    }
  }
  auto element = manager->CreateFiberScrollView(tag);

  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));
  element->SetNodeIndex(node_index);
  ON_NODE_CREATE(element);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY, "nodeIndex", node_index);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateText) {
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, FIBER_CREATE_TEXT);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateText, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateText);

  BASE_STATIC_STRING_DECL(kTag, "tag");

  base::String tag = BASE_STATIC_STRING(kElementTextTag);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  uint32_t node_index = kInvalidNodeIndex;
  if (argc > 1) {
    CONVERT_ARG(arg1, 1);
    const auto& custom_tag = arg1->GetProperty(kTag);
    if (custom_tag.IsString()) {
      tag = custom_tag.String();
    }
    const auto& nid = arg1->GetProperty(BASE_STATIC_STRING(kNodeIndex));
    if (nid.IsNumber()) {
      node_index = nid.Number();
    }
  }
  auto element = manager->CreateFiberText(tag);
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));
  element->SetNodeIndex(node_index);
  ON_NODE_CREATE(element);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY, "nodeIndex", node_index);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateImage) {
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, FIBER_CREATE_IMAGE);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateImage, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateImage);

  BASE_STATIC_STRING_DECL(kTag, "tag");

  base::String tag = BASE_STATIC_STRING(kElementImageTag);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  uint32_t node_index = kInvalidNodeIndex;
  if (argc > 1) {
    CONVERT_ARG(arg1, 1);
    const auto& custom_tag = arg1->GetProperty(kTag);
    if (custom_tag.IsString()) {
      tag = custom_tag.String();
    }
    const auto& nid = arg1->GetProperty(BASE_STATIC_STRING(kNodeIndex));
    if (nid.IsNumber()) {
      node_index = nid.Number();
    }
  }
  auto element = manager->CreateFiberImage(tag);
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));
  element->SetNodeIndex(node_index);
  ON_NODE_CREATE(element);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY, "nodeIndex", node_index);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateRawText) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_RAW_TEXT);
  // parameter size >= 1
  // [0] String -> raw text's content
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateRawText, 1);
  CONVERT_ARG(content, 0);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  auto element = manager->CreateFiberRawText();
  element->SetText(content->ToLepusValue());

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateIf) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_IF);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateIf, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateIf);
  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  BASE_STATIC_STRING_DECL(tag, "if");
  auto element = fml::AdoptRef<IfElement>(new IfElement(manager.get(), tag));
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateFor) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_FOR);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateFor, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateFor);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  BASE_STATIC_STRING_DECL(tag, "for");
  auto element = fml::AdoptRef<ForElement>(new ForElement(manager.get(), tag));
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateBlock) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_BLOCK);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateBlock, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateBlock);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  BASE_STATIC_STRING_DECL(tag, "block");
  auto element =
      fml::AdoptRef<BlockElement>(new BlockElement(manager.get(), tag));
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberAddConfig) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ADD_CONFIG);
  // parameter size = 3
  // [0] RefCounted -> element
  // [1] String -> key
  // [2] any -> value
  CHECK_ARGC_GE(FiberAddConfig, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberAddConfig);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberAddConfig);
  CONVERT_ARG(arg2, 2);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto self = GET_TASM_POINTER();
  bool deep_convert =
      self->page_proxy()->element_manager()->GetEnableParallelElement();
  element->AddConfig(arg1->String(), arg2->ToLepusValue(deep_convert));

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetConfig) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_CONFIG);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] any -> value
  CHECK_ARGC_GE(FiberSetConfig, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSetConfig);
  CONVERT_ARG(arg1, 1);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  if (arg1->IsObject()) {
    auto self = GET_TASM_POINTER();
    bool deep_convert =
        self->page_proxy()->element_manager()->GetEnableParallelElement();
    element->SetConfig(arg1->ToLepusValue(deep_convert));
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberCreateNonElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_NO_ELEMENT);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateImage, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateNonElement);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  auto element = manager->CreateFiberNoneElement();
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateWrapperElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_CREATE_WRAPPER_ELEMENT);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateImage, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number,
                                        FiberCreateWrapperElement);

  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();

  auto element = manager->CreateFiberWrapperElement();
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  if (argc > 1) {
    CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Object,
                                          FiberCreateWrapperElement);
    BASE_STATIC_STRING_DECL(kType, "type");
    const auto& wrapper_type = arg1->GetProperty(kType);
    if (wrapper_type.IsNumber()) {
      element->SetWrapperType(
          static_cast<WrapperElement::Type>(wrapper_type.Number()));
    }
  }

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberAppendElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_APPEND_ELEMENT);
  // parameter size = 2
  // [0] RefCounted -> parent element
  // [1] RefCounted -> child element
  CHECK_ARGC_GE(FiberAppendElement, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberAppendElement);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted,
                                        FiberAppendElement);
  auto parent = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto child = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());
  parent->InsertNode(child);

  ON_NODE_ADDED(child);
  RETURN(lepus::Value(std::move(child)));
}

RENDERER_FUNCTION_CC(FiberRemoveElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_REMOVE_ELEMENT);
  // parameter size = 2
  // [0] RefCounted -> parent element
  // [1] RefCounted -> child element
  CHECK_ARGC_GE(FiberRemoveElement, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberRemoveElement);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted,
                                        FiberRemoveElement);
  auto parent = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto child = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());

  // make sure to notify DevTool child removed before RemoveNode
  ON_NODE_REMOVED(child);

  parent->RemoveNode(child);

  RETURN(lepus::Value(std::move(child)));
}

RENDERER_FUNCTION_CC(FiberInsertElementBefore) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_INSERT_ELEMENT_BEFORE);
  // parameter size = 3
  // [0] RefCounted -> parent element
  // [1] RefCounted -> child element
  // [2] RefCounted|Number|null|Undefined -> ref element
  CHECK_ARGC_GE(FiberInsertElementBefore, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberInsertElementBefore);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted,
                                        FiberInsertElementBefore);
  CONVERT_ARG(arg2, 2)
  auto parent = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto child = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());
  if (arg2->IsRefCounted()) {
    auto ref = fml::static_ref_ptr_cast<Element>(arg2->RefCounted());
    parent->InsertNodeBefore(child, ref);
  } else {
    parent->InsertNode(child);
  }

  ON_NODE_ADDED(child);
  RETURN(lepus::Value(std::move(child)));
}

RENDERER_FUNCTION_CC(FiberInsertElementAt) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_INSERT_ELEMENT_AT);
  // parameter size = 3
  // [0] Element -> parent element
  // [1] Element -> child element
  // [2] Number -> index
  CHECK_ARGC_GE(FiberInsertElementAt, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberInsertElementAt);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted,
                                        FiberInsertElementAt);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number, FiberInsertElementAt);

  // A handle parent resolves to its Content Element, while a handle child
  // resolves to its current physical mount root. The single RefType branch in
  // each resolver is dispatch, not validation; callers own the reference ABI.
  auto parent = GetComposeContentOrFiberElementFromValue(*arg0);
  auto child = GetComposeMountRootOrFiberElementFromValue(*arg1);
  const auto index = static_cast<int32_t>(arg2->Number());
  const int64_t child_count = static_cast<int64_t>(parent->GetChildCount());
  if (index < 0 || static_cast<int64_t>(index) > child_count) {
    ElementAPIError(
        "FiberInsertElementAt index is out of bounds, index: %d, size: %lld",
        index, static_cast<long long>(child_count));
    RETURN_UNDEFINED();
  }

  parent->InsertNode(child, index);
  ON_NODE_ADDED(child);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberRemoveElementsAt) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_REMOVE_ELEMENTS_AT);
  // parameter size = 3
  // [0] Element -> parent element
  // [1] Number -> index
  // [2] Number -> count
  CHECK_ARGC_GE(FiberRemoveElementsAt, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberRemoveElementsAt);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberRemoveElementsAt);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number, FiberRemoveElementsAt);

  auto parent = GetComposeContentOrFiberElementFromValue(*arg0);

  const auto index = static_cast<int32_t>(arg1->Number());
  const auto count = static_cast<int32_t>(arg2->Number());
  const int64_t child_count = static_cast<int64_t>(parent->GetChildCount());
  const int64_t range_end =
      static_cast<int64_t>(index) + static_cast<int64_t>(count);
  if (index < 0 || count < 0 || static_cast<int64_t>(index) > child_count ||
      range_end > child_count) {
    ElementAPIError(
        "FiberRemoveElementsAt range is out of bounds, index: %d, count: %d, "
        "size: %lld",
        index, count, static_cast<long long>(child_count));
    RETURN_UNDEFINED();
  }

  base::InlineVector<fml::RefPtr<Element>, 16> removed_elements;
  for (int32_t offset = 0; offset < count; ++offset) {
    const auto child_index =
        static_cast<size_t>(static_cast<int64_t>(index) + offset);
    auto* child = parent->GetChildAt(child_index);
    if (child == nullptr) {
      ElementAPIError(
          "FiberRemoveElementsAt failed to resolve the complete child range");
      RETURN_UNDEFINED();
    }
    removed_elements.emplace_back(fml::RefPtr<Element>(child));
  }

  for (const auto& child : removed_elements) {
    ON_NODE_REMOVED(child);
    parent->RemoveNode(child);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberMoveElements) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_MOVE_ELEMENTS);
  // parameter size = 4
  // [0] Element -> parent element
  // [1] Number -> source index in the pre-change sequence
  // [2] Number -> destination index in the pre-change sequence
  // [3] Number -> count
  CHECK_ARGC_GE(FiberMoveElements, 4);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberMoveElements);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberMoveElements);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number, FiberMoveElements);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg3, 3, Number, FiberMoveElements);

  auto parent = GetComposeContentOrFiberElementFromValue(*arg0);

  const auto from = static_cast<int32_t>(arg1->Number());
  const auto to = static_cast<int32_t>(arg2->Number());
  const auto count = static_cast<int32_t>(arg3->Number());
  const int64_t child_count = static_cast<int64_t>(parent->GetChildCount());
  const int64_t source_end =
      static_cast<int64_t>(from) + static_cast<int64_t>(count);
  if (from < 0 || to < 0 || count < 0 ||
      static_cast<int64_t>(from) > child_count ||
      static_cast<int64_t>(to) > child_count || source_end > child_count) {
    ElementAPIError(
        "FiberMoveElements range is out of bounds, from: %d, to: %d, count: "
        "%d, size: %lld",
        from, to, count, static_cast<long long>(child_count));
    RETURN_UNDEFINED();
  }

  if (count == 0 || from == to || static_cast<int64_t>(to) == source_end) {
    RETURN_UNDEFINED();
  }
  if (from < to && static_cast<int64_t>(to) < source_end) {
    ElementAPIError(
        "FiberMoveElements destination overlaps the source range, from: %d, "
        "to: %d, count: %d",
        from, to, count);
    RETURN_UNDEFINED();
  }

  const int64_t destination =
      from > to ? static_cast<int64_t>(to)
                : static_cast<int64_t>(to) - static_cast<int64_t>(count);
  const int64_t destination_end = destination + static_cast<int64_t>(count);
  if (destination < 0 || destination > child_count - count ||
      destination_end - 1 > std::numeric_limits<int32_t>::max()) {
    ElementAPIError(
        "FiberMoveElements destination is out of bounds, from: %d, to: %d, "
        "count: %d, destination: %lld, size: %lld",
        from, to, count, static_cast<long long>(destination),
        static_cast<long long>(child_count));
    RETURN_UNDEFINED();
  }

  base::InlineVector<fml::RefPtr<Element>, 16> moving_elements;
  for (int32_t offset = 0; offset < count; ++offset) {
    const auto child_index =
        static_cast<size_t>(static_cast<int64_t>(from) + offset);
    auto* child = parent->GetChildAt(child_index);
    if (child == nullptr) {
      ElementAPIError(
          "FiberMoveElements failed to resolve the complete source range");
      RETURN_UNDEFINED();
    }
    moving_elements.emplace_back(fml::RefPtr<Element>(child));
  }

  const auto move_child = [&](int32_t offset) {
    const auto& child = moving_elements[offset];
    ON_NODE_REMOVED(child);
    parent->MoveNodeToIndex(child, static_cast<int32_t>(destination + offset));
    ON_NODE_ADDED(child);
  };
  // Move toward the destination from the nearest edge so each index is the
  // final position after detaching that child, preserving the range's order.
  if (from > to) {
    for (int32_t offset = 0; offset < count; ++offset) move_child(offset);
  } else {
    for (int32_t offset = count; offset > 0; --offset) move_child(offset - 1);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberFirstElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_FIRST_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> parent element
  CHECK_ARGC_GE(FiberFirstElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  constexpr const static int32_t kFirstElementIndex = 0;

  auto parent = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto child = parent->GetChildAt(kFirstElementIndex);
  if (child == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(lepus::Value(fml::RefPtr<Element>(child)));
}

RENDERER_FUNCTION_CC(FiberLastElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_LAST_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> parent element
  CHECK_ARGC_GE(FiberLastElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto parent = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  if (parent->GetChildCount() == 0) {
    RETURN_UNDEFINED();
  }
  auto child = parent->GetChildAt(parent->GetChildCount() - 1);
  if (child == nullptr) {
    RETURN_UNDEFINED();
  }
  RETURN(lepus::Value(fml::RefPtr<Element>(child)));
}

RENDERER_FUNCTION_CC(FiberNextElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_NEXT_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberNextElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto* element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted()).get();
  if (element->parent() == nullptr) {
    RETURN_UNDEFINED()
  }

  Element* next = element->next_sibling();
  if (next == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(lepus::Value(fml::RefPtr<Element>(next)));
}

RENDERER_FUNCTION_CC(FiberAsyncResolveElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ASYNC_RESOLVE_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> element to be async resolved
  // [return] undefined
  CHECK_ARGC_EQ(FiberAsyncResolveElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto* element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted()).get();
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberAsyncResolveElement);
  element->AsyncResolveProperty();

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberMarkAsyncResolveRoot) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_MARK_ASYNC_RESOLVE_ROOT);
  // parameter size = 1
  // [0] RefCounted -> element to be marked as subtree root for async resolve
  // [return] undefined
  CHECK_ARGC_EQ(FiberMarkAsyncResolveRoot, 1);
  CONVERT_ARG(arg0, 0);

  if (!arg0->RefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  element->MarkAsyncFlushRoot(true);

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberAsyncResolveSubtreeProperty) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ASYNC_RESOLVE_SUBTREE_PROPERTY);
  // parameter size = 1
  // [0] RefCounted | Null -> subtree root to be async resolved
  // [return] undefined
  CHECK_ARGC_EQ(FiberAsyncResolveSubtreeProperty, 1);
  CONVERT_ARG(arg0, 0);

  auto self = GET_TASM_POINTER();
  if (!self->page_proxy()->element_manager()->GetEnableParallelElement()) {
    RETURN_UNDEFINED();
  }

  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto* element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted()).get();
  element->DispatchAsyncResolveSubtreeProperty();

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberReplaceElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_REPLACE_ELEMENT);
  // parameter size = 2
  // [0] RefCounted -> new element
  // [1] RefCounted -> old element
  // [return] undefined
  CHECK_ARGC_GE(FiberReplaceElement, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberReplaceElement);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted,
                                        FiberReplaceElement);

  auto new_element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto old_element = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());

  // if new element == old element, return
  if (new_element->impl_id() == old_element->impl_id()) {
    LOGI("FiberReplaceElement parameters are the same, return directly.");
    RETURN_UNDEFINED();
  }

  auto* parent = old_element->parent();
  if (parent == nullptr) {
    LOGE("FiberReplaceElement failed since parent is null.");
    RETURN_UNDEFINED();
  }

  parent->InsertNodeBefore(new_element, old_element);

  ON_NODE_ADDED(new_element);
  ON_NODE_REMOVED(old_element);

  parent->RemoveNode(old_element);

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberReplaceElements) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_REPLACE_ELEMENTS);
  // parameter size = 3
  // [0] RefCounted -> parent
  // [0] RefCounted | Array | Null -> new element
  // [1] RefCounted | Array | Null -> old element
  // [return] undefined
  CHECK_ARGC_GE(FiberReplaceElements, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberReplaceElements);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);

  // Get parent
  auto* parent = fml::static_ref_ptr_cast<Element>(arg0->RefCounted()).get();
  if (parent == nullptr) {
    LOGE("FiberReplaceElements failed since parent is null.");
    RETURN_UNDEFINED();
  }

  std::function<void(base::Vector<fml::RefPtr<Element>>&, const lepus::Value&)>
      convert_function = [&](base::Vector<fml::RefPtr<Element>>& elements,
                             const lepus::Value& input) {
        if (input.IsRefCounted()) {
          elements.emplace_back(
              fml::static_ref_ptr_cast<Element>(input.RefCounted()));
        } else if (input.IsArrayOrJSArray()) {
          tasm::ForEachLepusValue(
              input, [&elements, &convert_function](const auto& index,
                                                    const auto& value) {
                convert_function(elements, value);
              });
        }
      };

  // Get inserted elements.
  base::InlineVector<fml::RefPtr<Element>, 16> inserted_elements{};
  convert_function(inserted_elements, *arg1);

  // Get removed elements.
  base::InlineVector<fml::RefPtr<Element>, 16> removed_elements{};
  convert_function(removed_elements, *arg2);

  // Perform a simple diff on the inserted_elements and removed_elements,
  // removing each element one by one until either inserted_elements
  // orremoved_elements are empty or the elements are not the same. Same applies
  // to the tail end.

  // need to determine the ref node: Get ref = remove.back.next_sibling
  // ref node is nullptr means to append to the end
  auto* last_old_element =
      !removed_elements.empty() ? removed_elements.back().get() : nullptr;

  EXEC_EXPR_FOR_INSPECTOR({
    for (const auto& child : removed_elements) {
      ON_NODE_REMOVED(child);
    }
  });

  auto* ref = last_old_element ? last_old_element->next_sibling() : nullptr;
  parent->ReplaceElements(inserted_elements, removed_elements, ref);

  EXEC_EXPR_FOR_INSPECTOR({
    for (const auto& child : inserted_elements) {
      ON_NODE_ADDED(child);
    }
  });
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSwapElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SWAP_ELEMENT);
  // parameter size = 2
  // [0] RefCounted -> left element
  // [1] RefCounted -> right element
  // [return] undefined
  CHECK_ARGC_GE(FiberSwapElement, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSwapElement);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, RefCounted, FiberSwapElement);

  auto left_element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto right_element = fml::static_ref_ptr_cast<Element>(arg1->RefCounted());

  auto* left_parent = left_element->parent();
  if (left_parent == nullptr) {
    LOGE("FiberSwapElement failed since left parent is null.");
    RETURN_UNDEFINED();
  }

  auto* right_parent = right_element->parent();
  if (right_parent == nullptr) {
    LOGE("FiberSwapElement failed since right parent is null.");
    RETURN_UNDEFINED();
  }

  auto left_index = left_parent->IndexOf(left_element.get());
  auto right_index = right_parent->IndexOf(right_element.get());

  ON_NODE_REMOVED(left_element);
  left_parent->RemoveNode(left_element);

  ON_NODE_REMOVED(right_element);
  right_parent->RemoveNode(right_element);

  // TODO(linxs): opt this logic.
  if (right_index < left_index) {
    right_parent->InsertNode(left_element, right_index);
    left_parent->InsertNode(right_element, left_index);
  } else {
    left_parent->InsertNode(right_element, left_index);
    right_parent->InsertNode(left_element, right_index);
  }

  ON_NODE_ADDED(left_element);
  ON_NODE_ADDED(right_element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetComposeMountElement) {
  CHECK_ARGC_EQ(FiberGetComposeMountElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted() || arg0->RefCounted()->GetRefType() !=
                                   lepus::RefType::kComposeElementHandle) {
    ElementAPIError("FiberGetComposeMountElement requires a Compose handle");
    RETURN_UNDEFINED();
  }
  auto handle =
      fml::static_ref_ptr_cast<ComposeElementHandle>(arg0->RefCounted());
  // Resolve on each call: a modifier update may replace the physical root while
  // the Compose handle remains stable. The returned value retains that Element.
  RETURN(lepus::Value(handle->mount_root()));
}

RENDERER_FUNCTION_CC(FiberGetComposeContentElement) {
  CHECK_ARGC_EQ(FiberGetComposeContentElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted() || arg0->RefCounted()->GetRefType() !=
                                   lepus::RefType::kComposeElementHandle) {
    ElementAPIError("FiberGetComposeContentElement requires a Compose handle");
    RETURN_UNDEFINED();
  }
  auto handle =
      fml::static_ref_ptr_cast<ComposeElementHandle>(arg0->RefCounted());
  RETURN(lepus::Value(handle->content_element()));
}

// This function accepts only one parameter, the 0th is the element. The return
// value is the element's parent.
RENDERER_FUNCTION_CC(FiberGetParent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_PARENT);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetParent, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto child = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto parent = child->parent();
  if (parent == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(lepus::Value(fml::RefPtr<Element>(parent)));
}

RENDERER_FUNCTION_CC(FiberGetChildren) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_CHILDREN);
  // parameter size = 1
  // [0] RefCounted -> parent element
  CHECK_ARGC_GE(FiberGetChildren, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto parent = GetComposeContentOrFiberElementFromValue(*arg0);

  auto ary = lepus::CArray::Create();
  const auto& children = parent->children();
  for (const auto& c : children) {
    ary->emplace_back(c);
  }
  RETURN(lepus::Value(std::move(ary)));
}

RENDERER_FUNCTION_CC(FiberIsTemplateElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_IS_TEMPLATE_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberIsTemplateElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN(lepus::Value(false));
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  RETURN(lepus::Value(element->IsTemplateElement()));
}

RENDERER_FUNCTION_CC(FiberIsPartElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_IS_PART_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberIsPartElement, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN(lepus::Value(false));
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  RETURN(lepus::Value(element->IsPartElement()));
}

RENDERER_FUNCTION_CC(FiberMarkTemplateElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_MARK_TEMPLATE_ELEMENT);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberMarkTemplateElement, 1);
  CONVERT_ARG(arg0, 0);
  if (arg0->IsRefCounted()) {
    auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
    element->MarkTemplateElement();
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberMarkPartElement) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_MARK_PART_ELEMENT);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] string -> id
  CHECK_ARGC_GE(FiberMarkPartElement, 2);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  if (arg0->IsRefCounted() && arg1->IsString()) {
    auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
    element->MarkPartElement(arg1->String());
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetTemplateParts) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_TEMPLATE_PARTS);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetTemplateParts, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  if (!element->IsTemplateElement()) {
    RETURN_UNDEFINED();
  }
  auto parts_map = TreeResolver::GetTemplateParts(element);
  RETURN(lepus::Value(std::move(parts_map)));
}

RENDERER_FUNCTION_CC(FiberCreateElementTemplate) {
  auto* self = GET_TASM_POINTER();

  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_ELEMENT_TEMPLATE);
  // Create one Element Template instance from the complete initial slot state.
  // parameter size >= 5
  // [0] String -> templateKey
  // [1] String | Null | Undefined -> bundleUrl
  // [2] Array | Null | Undefined -> attributeSlots
  // [3] Array | Null | Undefined -> childSlots
  // [4] Number -> uid
  // [5] Object | Null | Undefined -> options
  CHECK_ARGC_GE(FiberCreateElementTemplate, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, String,
                                        FiberCreateElementTemplate);
  if (argc < 5) {
    ElementAPIError("FiberCreateElementTemplate param 4 should be Number");
    RETURN_UNDEFINED();
  }

  std::string entry_name = tasm::DEFAULT_ENTRY_NAME;
  lepus::Value attribute_slots;
  lepus::Value child_slots;
  lepus::Value options;

  CONVERT_ARG(arg1, 1);
  if (arg1->IsString()) {
    entry_name = arg1->StdString();
  } else if (!arg1->IsNil() && !arg1->IsUndefined()) {
    ElementAPIError(
        "FiberCreateElementTemplate param 1 should be String or "
        "Null or Undefined");
    RETURN_UNDEFINED();
  }

  CONVERT_ARG(arg2, 2);
  if (arg2->IsArrayOrJSArray()) {
    attribute_slots = *arg2;
  } else if (!arg2->IsNil() && !arg2->IsUndefined()) {
    ElementAPIError(
        "FiberCreateElementTemplate param 2 should be Array or "
        "Null or Undefined");
    RETURN_UNDEFINED();
  }

  CONVERT_ARG(arg3, 3);
  if (arg3->IsArrayOrJSArray()) {
    child_slots = *arg3;
  } else if (!arg3->IsNil() && !arg3->IsUndefined()) {
    ElementAPIError(
        "FiberCreateElementTemplate param 3 should be Array or "
        "Null or Undefined");
    RETURN_UNDEFINED();
  }
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg4, 4, Number,
                                        FiberCreateElementTemplate);

  if (argc >= 6) {
    CONVERT_ARG(arg5, 5);
    if (arg5->IsObject()) {
      // For list items, the sixth argument carries __listItemPlatformInfo.
      // Convert the options before storing them in ElementTemplateInstance.
      options = arg5->ToLepusValue();
    } else if (!arg5->IsNil() && !arg5->IsUndefined()) {
      ElementAPIError(
          "FiberCreateElementTemplate param 5 should be Object or "
          "Null or Undefined");
      RETURN_UNDEFINED();
    }
  }

  auto* manager = self->page_proxy()->element_manager().get();
  auto instance = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  instance->SetTASM(self);
  instance->SetTemplateKey(arg0->String());
  instance->SetBundleUrl(base::String(entry_name));
  instance->SetAttributeSlots(attribute_slots);
  instance->SetOptions(options);
  instance->SetUid(*arg4);
  instance->InitializeChildSlots(child_slots);

  RETURN(lepus::Value(instance));
}

RENDERER_FUNCTION_CC(FiberCreateTypedElementTemplate) {
  auto* self = GET_TASM_POINTER();

  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_TYPED_ELEMENT_TEMPLATE);
  // Create one typed Element Template instance from its root tag and complete
  // initial state. Attributes are the root element's complete props snapshot.
  // parameter size >= 4
  // [0] String -> tag
  // [1] Object | Null | Undefined -> attributes
  // [2] Array | Null | Undefined -> childSlots
  // [3] Number -> uid
  // [4] Object | Null | Undefined -> options
  CHECK_ARGC_GE(FiberCreateTypedElementTemplate, 4);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, String,
                                        FiberCreateTypedElementTemplate);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg3, 3, Number,
                                        FiberCreateTypedElementTemplate);

  lepus::Value attributes;
  if (arg1->IsObject()) {
    attributes = *arg1;
  } else if (!arg1->IsNil() && !arg1->IsUndefined()) {
    ElementAPIError(
        "FiberCreateTypedElementTemplate param 1 should be Object or "
        "Null or Undefined");
    RETURN_UNDEFINED();
  }

  lepus::Value child_slots;
  if (arg2->IsArrayOrJSArray()) {
    child_slots = *arg2;
  } else if (!arg2->IsNil() && !arg2->IsUndefined()) {
    ElementAPIError(
        "FiberCreateTypedElementTemplate param 2 should be Array or "
        "Null or Undefined");
    RETURN_UNDEFINED();
  }

  lepus::Value options;
  if (argc >= 5) {
    CONVERT_ARG(arg4, 4);
    if (arg4->IsObject()) {
      options = arg4->ToLepusValue();
    } else if (!arg4->IsNil() && !arg4->IsUndefined()) {
      ElementAPIError(
          "FiberCreateTypedElementTemplate param 4 should be Object or "
          "Null or Undefined");
      RETURN_UNDEFINED();
    }
  }

  auto* manager = self->page_proxy()->element_manager().get();
  fml::RefPtr<ElementTemplateInstance> instance;
  if (arg0->String().IsEqual(kElementListTag)) {
    instance = fml::AdoptRef<ListElementTemplateInstance>(
        new ListElementTemplateInstance(manager));
  } else {
    instance = fml::AdoptRef<ElementTemplateInstance>(
        new ElementTemplateInstance(manager));
  }

  instance->SetTASM(self);
  instance->SetTypedTag(arg0->String());
  instance->SetAttributes(attributes);
  instance->SetOptions(options);
  instance->SetUid(*arg3);
  instance->InitializeChildSlots(child_slots);
  if (arg0->String().IsEqual(kElementPageTag)) {
    auto typed_page_root = instance->GetRoot();
    ON_NODE_ADDED(typed_page_root);
  }

  RETURN(lepus::Value(instance));
}

RENDERER_FUNCTION_CC(FiberGetElementByAttrSlot) {
  CHECK_ARGC_GE(FiberGetElementByAttrSlot, 2);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  auto slot_index = DecodeElementTemplateSlotIndex(*arg1);
  if (instance == nullptr || !slot_index.has_value()) {
    RETURN(lepus::Value());
  }
  auto element = instance->GetElementByAttrSlot(*slot_index);
  if (element == nullptr) {
    RETURN(lepus::Value());
  }
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberSetAttributeOfElementTemplate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_ATTRIBUTE_OF_ELEMENT_TEMPLATE);
  // Update one dynamic Attribute Slot on an existing template instance.
  // parameter size >= 3
  // [0] RefCounted -> templateInstance
  // [1] Number -> attributeSlotIndex
  // [2] any | Null -> value
  CHECK_ARGC_GE(FiberSetAttributeOfElementTemplate, 3);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  auto attribute_slot_index = DecodeElementTemplateSlotIndex(*arg1);
  if (instance == nullptr || !attribute_slot_index.has_value()) {
    RETURN_UNDEFINED();
  }
  instance->SetAttributeSlot(*attribute_slot_index, *arg2);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetListItemInfoOfTemplate) {
  // Update the logical item's platform info without writing an attribute slot.
  // [0] RefCounted -> item template instance
  // [1] Object | Null | Undefined -> platformInfo
  CHECK_ARGC_GE(FiberSetListItemInfoOfTemplate, 2);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  if (instance == nullptr) {
    RETURN_UNDEFINED();
  }
  lepus::Value platform_info;
  if (arg1->IsObject()) {
    platform_info = *arg1;
  } else if (!arg1->IsNil() && !arg1->IsUndefined()) {
    ElementAPIError(
        "FiberSetListItemInfoOfTemplate param 1 should be "
        "Object or Null or Undefined");
    RETURN_UNDEFINED();
  }
  instance->SetListItemPlatformInfo(platform_info);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberInsertNodeToElementTemplate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_INSERT_NODE_TO_ELEMENT_TEMPLATE);
  // Insert one node into one dynamic Child Slot before the reference node, or
  // append it when the reference node is empty.
  // parameter size >= 3
  // [0] RefCounted -> templateInstance
  // [1] Number -> childSlotIndex
  // [2] RefCounted -> child templateInstance
  // [3] RefCounted | Null | Undefined -> reference templateInstance
  CHECK_ARGC_GE(FiberInsertNodeToElementTemplate, 3);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  auto child_slot_index = DecodeElementTemplateSlotIndex(*arg1);
  if (instance == nullptr || !child_slot_index.has_value()) {
    RETURN_UNDEFINED();
  }
  if (!IsElementTemplateHandle(*arg2)) {
    ElementAPIError(
        "FiberInsertNodeToElementTemplate param 2 should be "
        "ElementTemplateHandle");
    RETURN_UNDEFINED();
  }
  if (instance->IsTypedTemplate() && *child_slot_index != 0) {
    ElementAPIError(
        "FiberInsertNodeToElementTemplate typed template only supports "
        "child slot 0");
    RETURN_UNDEFINED();
  }
  lepus::Value ref_node;
  if (argc >= 4) {
    CONVERT_ARG(arg3, 3);
    if (arg3->IsRefCounted()) {
      if (!IsElementTemplateHandle(*arg3)) {
        ElementAPIError(
            "FiberInsertNodeToElementTemplate param 3 should be "
            "ElementTemplateHandle or Null or Undefined");
        RETURN_UNDEFINED();
      }
      ref_node = *arg3;
    } else if (!arg3->IsNil() && !arg3->IsUndefined()) {
      RETURN_UNDEFINED();
    }
  }
  instance->InsertNodeIntoChildSlot(*child_slot_index, *arg2, ref_node);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberRemoveNodeFromElementTemplate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_REMOVE_NODE_FROM_ELEMENT_TEMPLATE);
  // Remove one node from one dynamic Child Slot.
  // parameter size >= 3
  // [0] RefCounted -> templateInstance
  // [1] Number -> childSlotIndex
  // [2] RefCounted -> child templateInstance
  CHECK_ARGC_GE(FiberRemoveNodeFromElementTemplate, 3);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  auto child_slot_index = DecodeElementTemplateSlotIndex(*arg1);
  if (instance == nullptr || !child_slot_index.has_value()) {
    RETURN_UNDEFINED();
  }
  if (!IsElementTemplateHandle(*arg2)) {
    ElementAPIError(
        "FiberRemoveNodeFromElementTemplate param 2 should be "
        "ElementTemplateHandle");
    RETURN_UNDEFINED();
  }
  if (instance->IsTypedTemplate() && *child_slot_index != 0) {
    ElementAPIError(
        "FiberRemoveNodeFromElementTemplate typed template only supports "
        "child slot 0");
    RETURN_UNDEFINED();
  }
  instance->RemoveNodeFromChildSlot(*child_slot_index, *arg2);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberReplaceElementTemplateSlotChildren) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              FIBER_REPLACE_ELEMENT_TEMPLATE_SLOT_CHILDREN);
  // Replace all children in one dynamic Child Slot.
  // parameter size >= 3
  // [0] RefCounted -> templateInstance
  // [1] Number -> childSlotIndex
  // [2] Array | Null | Undefined -> children
  if (argc < 3) {
    ElementAPIError(
        "FiberReplaceElementTemplateSlotChildren expects at least 3 arguments");
    RETURN(lepus::Value(false));
  }
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  auto child_slot_index = DecodeElementTemplateSlotIndex(*arg1);
  if (instance == nullptr || !child_slot_index.has_value()) {
    RETURN(lepus::Value(false));
  }
  if (instance->IsListTemplate()) {
    ElementAPIError(
        "FiberReplaceElementTemplateSlotChildren does not support typed list "
        "templates");
    RETURN(lepus::Value(false));
  }
  if (instance->IsTypedTemplate() && *child_slot_index != 0) {
    ElementAPIError(
        "FiberReplaceElementTemplateSlotChildren typed template only supports "
        "child slot 0");
    RETURN(lepus::Value(false));
  }
  if (!arg2->IsArrayOrJSArray() && !arg2->IsNil() && !arg2->IsUndefined() &&
      !arg2->IsEmpty()) {
    ElementAPIError(
        "FiberReplaceElementTemplateSlotChildren param 2 should be Array, "
        "Null, or Undefined");
    RETURN(lepus::Value(false));
  }
  RETURN(lepus::Value(instance->ReplaceChildSlot(*child_slot_index, *arg2)));
}

RENDERER_FUNCTION_CC(FiberSerializeElementTemplate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SERIALIZE_ELEMENT_TEMPLATE);
  // Serialize one template instance into machine-consumable slot-aligned data.
  // parameter size >= 1
  // [0] RefCounted -> templateInstance
  CHECK_ARGC_GE(FiberSerializeElementTemplate, 1);
  CONVERT_ARG(arg0, 0);
  auto* instance = GetElementTemplateInstanceFromValue(*arg0);
  if (instance == nullptr) {
    RETURN_UNDEFINED();
  }
  RETURN(instance->Serialize());
}

RENDERER_FUNCTION_CC(FiberCloneElement) {
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] Object | Undefined | Null -> options
  CHECK_ARGC_GE(FiberCloneElement, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberCloneElement);

  TreeResolver::CloningDepth depth = TreeResolver::CloningDepth::kSingle;
  bool clone_resolved_props = true;
  if (argc > 1) {
    CONVERT_ARG(arg1, 1);
    if (arg1->IsObject()) {
      auto sDepth = BASE_STATIC_STRING(kDepth);
      auto sCloneResolvedProps = BASE_STATIC_STRING(kCloneResolvedProps);

      lepus::Value maybe_depth = arg1->GetProperty(sDepth);
      if (maybe_depth.IsNumber()) {
        depth = static_cast<TreeResolver::CloningDepth>(
            static_cast<uint32_t>(maybe_depth.Number()));
      }
      lepus::Value maybe_clone_resolved_props =
          arg1->GetProperty(sCloneResolvedProps);
      if (maybe_clone_resolved_props.IsBool()) {
        clone_resolved_props = maybe_clone_resolved_props.Bool();
      }
    }
  }

  auto* self = GET_TASM_POINTER();
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());

  if (clone_resolved_props && element->flush_required() &&
      element->IsAttached()) {
    element->FlushActionsAsRoot();
  }

  const std::shared_ptr<CSSStyleSheetManager>& style_sheet_manager =
      self->style_sheet_manager(DEFAULT_ENTRY_NAME);
  // Count the usage of __CloneElement. If the feature counter of the next
  // release shows no usage, remove the element clone related logic.
  report::FeatureCounter::Instance()->Count(
      report::LynxFeature::CPP_ELEMENT_CLONE);
  return lepus::Value(TreeResolver::CloneElements(element, style_sheet_manager,
                                                  clone_resolved_props, depth));
}

RENDERER_FUNCTION_CC(FiberElementIsEqual) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_IS_EQUAL);
  // parameter size = 2
  // [0] RefCounted -> left element
  // [1] RefCounted -> right element
  CHECK_ARGC_GE(FiberElementIsEqual, 2);
  CONVERT_ARG(arg0, 0)
  CONVERT_ARG(arg1, 1)

  if (!arg0->RefCounted() || !arg1->RefCounted()) {
    return lepus::Value(false);
  }

  auto left = fml::static_ref_ptr_cast<Element>(arg0->RefCounted()).get();
  auto right = fml::static_ref_ptr_cast<Element>(arg1->RefCounted()).get();
  RETURN(lepus::Value(left == right));
}

RENDERER_FUNCTION_CC(FiberGetElementUniqueID) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ELEMENT_UNIQUE_ID);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetElementUniqueID, 1);
  CONVERT_ARG(arg0, 0);
  int64_t unique_id = -1;
  if (arg0->IsRefCounted()) {
    auto element = GetComposeContentOrFiberElementFromValue(*arg0);
    if (element) unique_id = element->impl_id();
  }
  RETURN(lepus::Value(unique_id));
}

RENDERER_FUNCTION_CC(FiberGetTag) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_TAG);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetTag, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  RETURN(lepus::Value(element->GetTag()));
}

RENDERER_FUNCTION_CC(FiberSetAttribute) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_ATTRIBUTE);
  // parameter size = 3
  // [0] RefCounted -> element
  // [1] String/Number -> key
  // [2] any -> value
  CHECK_ARGC_GE(FiberSetAttribute, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSetAttribute);
  auto element = GetComposeContentOrFiberElementFromValue(*arg0);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  uint32_t type = static_cast<uint32_t>(arg1->Number());
  if (type == 0) {
    auto string_type = arg1->StringView();
    if (string_type.empty()) {
      ElementAPIError("FiberSetAttribute param 1 is empty string, bad type");
      RETURN_UNDEFINED();
    }
    CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetAttribute);
    auto self = GET_TASM_POINTER();
    bool deep_convert =
        self->page_proxy()->element_manager()->GetEnableParallelElement();
    element->SetAttribute(arg1->String(), arg2->ToLepusValue(deep_convert));
  } else {
    auto key = static_cast<ElementBuiltInAttributeEnum>(type);
    element->SetBuiltinAttribute(key, *arg2);
  }
  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

// __GetAttributeByName accepts two parameters, the first parameter is the
// element, and the second parameter is a string, which is the attribute key. It
// returns the value corresponding to this attribute key, if there is no
// corresponding attribute, it returns null.
RENDERER_FUNCTION_CC(FiberGetAttributeByName) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ATTRIBUTE_BY_NAME);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] String -> key
  CHECK_ARGC_GE(FiberGetAttributeByName, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberGetAttributeByName);
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CONVERT_ARG(arg1, 1);
  uint32_t type = static_cast<uint32_t>(arg1->Number());
  if (type == 0) {
    auto string_type = arg1->StringView();
    if (string_type.empty()) {
      ElementAPIError(
          "FiberGetAttributeByName param 1 is empty string, bad type");
      RETURN_UNDEFINED();
    }
    const auto& attr_std_map = element->data_model()->attributes();
    auto iter = attr_std_map.find(arg1->String());
    if (iter == attr_std_map.end()) {
      RETURN_UNDEFINED();
    }
    RETURN(iter->second);
  } else {
    const auto& builtin_attr_map = element->builtin_attr_map();
    if (builtin_attr_map.has_value()) {
      auto iter = builtin_attr_map->find(type);
      if (iter != builtin_attr_map->end()) {
        RETURN(iter->second);
      }
    }
    RETURN_UNDEFINED();
  }
  RETURN_UNDEFINED();
}

// __GetAttributeNames accepts one parameter, which is the element. It returns
// an array, which are the attribute keys of the element. If there are no
// attributes, it returns an empty array.
RENDERER_FUNCTION_CC(FiberGetAttributeNames) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ATTRIBUTE_NAMES);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetAttributeNames, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberGetAttributeNames);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto ary = lepus::CArray::Create();

  const auto& attr_std_map = element->data_model()->attributes();
  for (const auto& pair : attr_std_map) {
    ary->emplace_back(pair.first);
  }

  const auto& builtin_attr_map = element->builtin_attr_map();
  if (builtin_attr_map.has_value()) {
    for (const auto& pair : *builtin_attr_map) {
      ary->emplace_back(pair.first);
    }
  }

  RETURN(lepus::Value(std::move(ary)));
}

RENDERER_FUNCTION_CC(FiberGetAttributes) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ATTRIBUTES);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetAttributes, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  const auto& attr_std_map = element->data_model()->attributes();

  lepus::Value res(lepus::Dictionary::Create());
  for (const auto& pair : attr_std_map) {
    res.SetProperty(pair.first, pair.second);
  }

  const auto& builtin_attr_map = element->builtin_attr_map();
  if (builtin_attr_map.has_value()) {
    for (const auto& pair : *builtin_attr_map) {
      res.SetProperty(base::String(std::to_string(pair.first)), pair.second);
    }
  }

  RETURN(res);
}

RENDERER_FUNCTION_CC(FiberAddClass) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ADD_CLASS);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] String -> class name
  CHECK_ARGC_GE(FiberAddClass, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberAddClass);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberAddClass);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberAddClass);
  element->OnClassChanged(element->classes(), {arg1->String()});
  element->SetClass(arg1->String());
  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetClasses) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_CLASSES);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] String -> classes
  CHECK_ARGC_GE(FiberSetClasses, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSetClasses);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberSetClasses);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetClasses);
  auto clazz = arg1->String();
  ClassList old_classes = element->ReleaseClasses();
  element->RemoveAllClass();
  if (clazz.empty()) {
    element->OnClassChanged(old_classes, {});
    ON_NODE_MODIFIED(element);
    RETURN_UNDEFINED();
  }

  if (clazz.str().find_first_of(" \t\n\f\r") == std::string::npos) {
    element->SetClass(clazz);
    element->OnClassChanged(old_classes, {clazz});
    ON_NODE_MODIFIED(element);
    RETURN_UNDEFINED();
  }

  ClassList classes = SplitClasses(clazz.c_str(), clazz.length());
  if (classes.empty()) {
    element->OnClassChanged(old_classes, {});
    RETURN_UNDEFINED();
  }

  element->SetClasses(std::move(classes));

  element->OnClassChanged(old_classes, element->classes());
  ON_NODE_MODIFIED(element);

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetClasses) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_CLASSES);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetClasses, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto ary = lepus::CArray::Create();
  for (const auto& c : element->classes()) {
    ary->emplace_back(c);
  }
  RETURN(lepus::Value(std::move(ary)));
}

RENDERER_FUNCTION_CC(FiberAddInlineStyle) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ADD_INLINE_STYLE);
  // parameter size = 3
  // [0] RefCounted -> element
  // [1] Number | String -> css property id
  // [2] value -> style
  CHECK_ARGC_GE(FiberAddInlineStyle, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberAddInlineStyle);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberAddInlineStyle);
  // If the arg1 is a string, then arg1->Number() will return 0, which is an
  // illegal CSS property id. And then, execute
  // CSSProperty::GetPropertyID(arg1->String()) to get the CSS property id.
  CSSPropertyID id = static_cast<CSSPropertyID>(arg1->Number());
  if (UNLIKELY(id == CSSPropertyID::kPropertyStart)) {
    id = CSSProperty::GetPropertyID(arg1->String());
  }
  const lepus::Value value = arg2->ToLepusValue();
  element->SetStyle(id, value);

  // TODO(luochangan.adrian): Consider merging this observation path into
  // DOM.attributeModified, but changing its emission timing may be a breaking
  // change.
  EXEC_EXPR_FOR_INSPECTOR({
    if (CSSProperty::IsPropertyValid(id)) {
      auto* observer = element->element_manager()->inspector_element_observer();
      if (observer != nullptr) {
        observer->OnAddInlineStyle(element->impl_id(), id, value);
      }
    }
  });

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetInlineStyles) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_INLINE_STYLES);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] String -> inline-style
  CHECK_ARGC_GE(FiberSetInlineStyles, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberSetInlineStyles);
  CONVERT_ARG(arg1, 1);
  auto element = GetComposeContentOrFiberElementFromValue(*arg0);
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetInlineStyles);

  // Since FiberSetInlineStyles means clear the previous value and set the new
  // value, then, call RemoveAllInlineStyles before calling the element's
  // SetStyle.
  element->RemoveAllInlineStyles();

  if (arg1->IsString()) {
    element->SetRawInlineStyles(arg1->String());
  } else if (arg1->IsObject()) {
    tasm::CSSVariableMap changed_css_vars;
    if (element->IsCSSInlineVariablesEnabled()) {
      element->data_model()->MoveAndClearCSSInlineVariables(&changed_css_vars);
    }
    // TODO(linxs): opt this function, should diff first. Use
    tasm::ForEachLepusValue(*arg1, [&](const lepus::Value& key,
                                       const lepus::Value& value) {
      auto key_string_view = key.StringView();
      if (CSSProperty::IsCustomProperty(
              key_string_view.data(),
              static_cast<uint32_t>(key_string_view.length()))) {
        if (element->IsCSSInlineVariablesEnabled()) {
          element->data_model()->UpdateCSSInlineVariables(
              key.String(), value.IsString() ? value.String()
                                             : base::String(value.ToString()));
        }
      } else {
        auto id = CSSProperty::GetPropertyID(
            base::CamelCaseToDashCase(key_string_view));
        if (CSSProperty::IsPropertyValid(id)) {
          element->SetStyle(id, value.ToLepusValue());
        }
      }
    });
    // Propagate CSS custom property changes to self and descendants.
    if (element->IsCSSInlineVariablesEnabled()) {
      element->data_model()->UpdateInlineStyleChangedVars(&changed_css_vars);
      if (!changed_css_vars.empty()) {
        auto table = lepus::Dictionary::Create();
        for (const auto& iter : changed_css_vars) {
          table.get()->SetValue(iter.first, iter.second);
        }
        auto css_var_table = lepus::Value(std::move(table));
        element->MarkCustomPropertiesDirty();
        if (element->IsRelatedCSSVariableUpdated(element->data_model(),
                                                 css_var_table)) {
          element->MarkStyleDirty(false);
        }
        element->RecursivelyMarkChildrenCSSVariableDirty(css_var_table);
      }
    }
  } else if (!arg1->IsEmpty()) {
    // If arg1 is not string, not obejct and not empty
    ElementAPIError(
        "FiberSetInlineStyles: params 1 should use String or Object");
    RETURN_UNDEFINED();
  }

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetInlineStyles) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_INLINE_STYLES);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetInlineStyles, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberGetInlineStyles);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  RETURN(lepus::Value(element->GetRawInlineStyles()));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetParsedStyles) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_PARSED_STYLES);
  // parameter size >= 2
  // [0] RefCounted -> element
  // [1] String -> parsed styles' key
  // [2] Object | Undefined | Null -> options
  CHECK_ARGC_GE(FiberSetParsedStyles, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberSetParsedStyles);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberSetParsedStyles);
  CONVERT_ARG(arg2, 2);

  std::string entry_name = tasm::DEFAULT_ENTRY_NAME;
  if (arg2->IsObject()) {
    BASE_STATIC_STRING_DECL(kEntryName, "entryName");
    const auto& entry_name_prop = arg2->GetProperty(kEntryName);
    if (entry_name_prop.IsString()) {
      entry_name = entry_name_prop.ToString();
    }
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetParsedStyles);
  auto entry = GET_TASM_POINTER()->FindTemplateEntry(entry_name);
  element->SetParsedStyles(*(entry->GetParsedStyles(arg1->StdString())), *arg2);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetComputedStyles) {
  // TODO(songshourui.null): impl this later
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetComputedStyleByKey) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_COMPUTED_STYLE_BY_KEY);
  CHECK_ARGC_EQ(FiberGetComputedStyleByKey, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberGetComputedStyleByKey);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String,
                                        FiberGetComputedStyleByKey);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  auto name = arg1->String();

  auto value = element->GetComputedStyleByKey(name);
  RETURN(value);
}

// This function accepts four parameters, the 0th is the element, the 1st is the
// event name, the 2nd is the event type, and the 3rd is the event function.
// When func is undefined, delete the corresponding event; when it is string,
// overwrite the previous name and type and add the corresponding js event; when
// it is callable, overwrite the previous name and type and add the
// corresponding lepus event.
RENDERER_FUNCTION_CC(FiberAddEvent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ADD_EVENT);
  // parameter size = 4
  // [0] RefCounted -> element
  // [1] String -> type
  // [2] String -> name
  // [3] String/Function -> function
  CHECK_ARGC_GE(FiberAddEvent, 4);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberAddEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(type, 1, String, FiberAddEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(name, 2, String, FiberAddEvent);
  CONVERT_ARG(callback, 3);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberAddEvent);
  element->FiberAddEvent(type->String(), name->String(), *callback,
                         LEPUS_CONTEXT()->name());

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(CreateGestureDetector) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CREATE_GESTURE_DETECTOR);
  // parameter size = 5
  // [0] RefCounted -> element/vdom
  // [1] (long)id -> gesture id
  // [2] (int)type -> gesture type
  // [3] Array callback -> events : [{name, script, function}]
  // [4] Array map -> relation map : {{"simultaneous" : [id1,id2...]},
  // "waitFor" : [id1,id2...]}}
  // Note: The code assumes that these arguments are provided correctly and in
  // the expected order.

  // Check if the required number of arguments (5) is present for the function
  // call.
  DCHECK(ARGC() >= 5);

  // Convert and validate input arguments.
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, CPointer,
                                        CreateGestureDetector);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, CreateGestureDetector);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number, CreateGestureDetector);
  CONVERT_ARG(callbacksConfigs, 3);
  CONVERT_ARG(relationMap, 4);

  // Extract the "callbacks" property from the input "callbacksConfigs"
  // argument.
  BASE_STATIC_STRING_DECL(kCallbacks, "callbacks");
  auto callbacks = callbacksConfigs->GetProperty(kCallbacks);

  // Check if the extracted "callbacks" property is an array or a JavaScript
  // array. If not, return undefined and log an info message.
  if (!callbacks.IsArrayOrJSArray()) {
    LOGI("CreateGestureDetector failed since callbacks is not array.");
    RETURN_UNDEFINED();
  }

  // Create a GestureDetector object using the extracted data.
  GestureDetectorImpl detector(static_cast<uint32_t>(arg1->Number()),
                               static_cast<GestureType>(arg2->Number()),
                               *callbacksConfigs, *relationMap,
                               LEPUS_CONTEXT());

  // Set the created GestureDetector object for the
  // specified gesture id.
  reinterpret_cast<RadonNode*>(arg0->CPoint())
      ->SetGestureDetector(static_cast<uint32_t>(arg1->Number()), detector);

  // Return undefined to indicate successful function execution.
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetGestureDetector) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_GESTURE_DETECTOR);
  // parameter size = 5
  // [0] RefCounted -> element/vdom
  // [1] (long)id -> gesture id
  // [2] (int)type -> gesture type
  // [3] Array callback -> events : [{name, script, function}]
  // [4] Array map -> relation map : {{"simultaneous" : [id1,id2...]},
  // "waitFor" : [id1,id2...]}}
  // Note: The code assumes that these arguments are provided correctly and in
  // the expected order.

  // Check if the required number of arguments (5) is present for the function
  // call.
  DCHECK(ARGC() >= 5);

  // Convert and validate input arguments.
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberSetGestureDetector);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number,
                                        FiberSetGestureDetector);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number,
                                        FiberSetGestureDetector);
  CONVERT_ARG(callbacksConfigs, 3);
  CONVERT_ARG(relationMap, 4);

  // Extract the "callbacks" property from the input "callbacksConfigs"
  // argument.
  BASE_STATIC_STRING_DECL(kCallbacks, "callbacks");
  auto callbacks = callbacksConfigs->GetProperty(kCallbacks);

  // Check if the extracted "callbacks" property is an array or a JavaScript
  // array. If not, return undefined and log an info message.
  if (!callbacks.IsArrayOrJSArray()) {
    LOGI("FiberSetGestureDetector failed since callbacks is not array.");
    RETURN_UNDEFINED();
  }

  // Create a GestureDetector object using the extracted data.
  GestureDetectorImpl detector(static_cast<uint32_t>(arg1->Number()),
                               static_cast<GestureType>(arg2->Number()),
                               *callbacksConfigs, *relationMap,
                               LEPUS_CONTEXT());

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetGestureDetector);
  element->SetGestureDetector(static_cast<uint32_t>(arg1->Number()), detector);

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberRemoveGestureDetector) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_REMOVE_GESTURE_DETECTOR);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] (long)id -> gesture id
  //...
  CHECK_ARGC_GE(FiberRemoveGestureDetector, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberRemoveGestureDetector);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number,
                                        FiberRemoveGestureDetector);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberRemoveGestureDetector);
  element->RemoveGestureDetector((*arg1).Number());

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetGestureState) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_GESTURE_STATE);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] (long)id -> gesture id
  // [2] (int)state -> gesture state  ACTIVE - 1 FAIL - 2 END - 3

  CHECK_ARGC_GE(FiberSetGestureState, 3);

  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberSetGestureState);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberSetGestureState);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Number, FiberSetGestureState);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());

  element->SetGestureDetectorState(arg1->Number(), arg2->Number());

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

// This method is used to handle whether Native Gesture allows internal elements
// to consume the gesture or lets elements outside of lynxView consume the
// gesture.
RENDERER_FUNCTION_CC(FiberConsumeGesture) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CONSUME_GESTURE);
  // parameter size = 3
  // [0] RefCounted -> element
  // [1] (long)id -> gesture id
  // [2] (any)params -> func params { inner: boolean,
  // consume: boolean}

  CHECK_ARGC_GE(FiberConsumeGesture, 3);

  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberConsumeGesture);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberConsumeGesture);
  CONVERT_ARG(arg2, 2);
  if (!arg2->IsObject()) {
    LOGW(
        "FiberConsumeGesture parameter must contain type, and type must be "
        "object.");
    RETURN_UNDEFINED();
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  element->ConsumeGesture(arg1->Number(), arg2->ToLepusValue());

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

// The function accepts two parameters, the 0th is element and the 1st is Array
// composited by event object, which must contain name and type, plus one of
// function or piperEventContent. When this function is executed, the element's
// all events will be deleted first, and then the array will be traversed to add
// corresponding events.
RENDERER_FUNCTION_CC(FiberSetEvents) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_EVENTS);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] Array -> events : [{name, type, function | piperEventContent}]
  CHECK_ARGC_GE(FiberSetEvents, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSetEvents);
  CONVERT_ARG(callbacks, 1);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetEvents);

  auto* manager = element->element_manager();
  if (manager != nullptr && manager->EnableEventHandleRefactor()) {
    auto event_listener_map = element->GetEventListenerMap();
    event_listener_map->RemoveAll();
  }

  element->RemoveAllEvents();

  if (!callbacks->IsArrayOrJSArray()) {
    ON_NODE_MODIFIED(element);
    RETURN_UNDEFINED();
  }

  std::string context_name = LEPUS_CONTEXT()->name();
  ForEachLepusValue(*callbacks, [&element, context_name](
                                    const lepus::Value& index,
                                    const lepus::Value& value) {
    BASE_STATIC_STRING_DECL(kName, "name");
    BASE_STATIC_STRING_DECL(kType, "type");
    BASE_STATIC_STRING_DECL(kFunction, "function");
    BASE_STATIC_STRING_DECL(kPiperEventContent, "piperEventContent");

    const auto& name = value.GetProperty(kName);
    const auto& type = value.GetProperty(kType);
    const auto& callback = value.GetProperty(kFunction);
    const auto& piper_event_content = value.GetProperty(kPiperEventContent);

    if (!name.IsString()) {
      LOGW("FiberSetEvents' "
           << value.Number()
           << " parameter must contain name, and name must be string.");
      return;
    }
    if (!type.IsString()) {
      LOGW("FiberSetEvents' "
           << value.Number()
           << " parameter must contain type, and type must be string.");
      return;
    }

    if (piper_event_content.IsArrayOrJSArray()) {
      std::vector<std::pair<base::String, lepus::Value>> piper_events;
      bool is_valid_piper_event = true;
      ForEachLepusValue(
          piper_event_content,
          [&is_valid_piper_event, &piper_events](const lepus::Value&,
                                                 const lepus::Value& content) {
            const auto& piper_function_name = content.GetProperty(
                BASE_STATIC_STRING(PiperEventContent::kPiperFunctionName));
            const auto& piper_function_args = content.GetProperty(
                BASE_STATIC_STRING(PiperEventContent::kPiperFuncArgs));
            if (!piper_function_name.IsString()) {
              is_valid_piper_event = false;
              return;
            }
            piper_events.emplace_back(piper_function_name.String(),
                                      piper_function_args);
          });
      if (!is_valid_piper_event) {
        LOGW("FiberSetEvents' " << value.Number()
                                << " piperEventContent must contain a string "
                                   "piperFunctionName.");
        return;
      }
      element->FiberAddPiperEvent(type.String(), name.String(),
                                  std::move(piper_events));
    } else if (callback.IsString() || callback.IsCallable() ||
               callback.IsObject()) {
      element->FiberAddEvent(type.String(), name.String(), callback,
                             context_name);
    } else {
      LOGW("FiberSetEvents' " << value.Number()
                              << " parameter must contain callback, and "
                                 "callback must be string, callable, or "
                                 "piperEventContent.");
    }
  });

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

// Adapts the LEPUS binding to ModifierElement. The owner retains its physical
// root entirely in native code; callers keep only the stable opaque handle.
RENDERER_FUNCTION_CC(FiberSetComposeModifier) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_COMPOSE_MODIFIER);
  // parameter size >= 2
  // [0] RefCounted -> Modifier owner element
  // [1] Object | Null | Undefined -> modifier chain tail node
  CHECK_ARGC_GE(FiberSetComposeModifier, 2);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG(arg1, 1);

  auto handle =
      fml::static_ref_ptr_cast<ComposeElementHandle>(arg0->RefCounted());
  if (!arg1->IsObject() && !arg1->IsEmpty()) {
    ElementAPIError(
        "FiberSetComposeModifier: param 1 should be an Object, null or "
        "undefined");
    RETURN_UNDEFINED();
  }
  auto owner = handle->content_element();
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(owner, FiberSetComposeModifier);

  auto result =
      ComposeModifierApplicator::Apply(handle.get(), *arg1, LEPUS_CONTEXT());
  if (!result.success) {
    ElementAPIError(
        "FiberSetComposeModifier: invalid Modifier plan for owner %d at "
        "chain position %zu: %s",
        owner->impl_id(), result.error_position, result.error_message.c_str());
    RETURN_UNDEFINED();
  }

  ON_NODE_MODIFIED(owner);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(InvalidateElement) {
  CHECK_ARGC_GE(InvalidateElement, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, InvalidateElement);
  const auto type = arg0->RefCounted()->GetRefType();
  if (type != lepus::RefType::kElement &&
      type != lepus::RefType::kComposeElementHandle) {
    ElementAPIError("InvalidateElement: param 0 should be an Element");
    RETURN_UNDEFINED();
  }
  auto content = GetComposeContentOrFiberElementFromValue(*arg0);
  if (!content->element_manager()->IsFragmentLayerRenderModeOn()) {
    RETURN_UNDEFINED();
  }
  auto root = GetComposeMountRootOrFiberElementFromValue(*arg0);
  // An opaque Compose handle owns its Modifier boundaries as well as content.
  // Mark every owned Fragment, including nested independent platform layers.
  // This binding explicitly invalidates both content and layer properties;
  // Fragment's ordinary content-redraw API keeps the two phases independent.
  // The caller submits these updates through the ordinary FlushElementTree
  // path.
  for (auto* target = root.get(); target; target = target->GetChildAt(0)) {
    auto* fragment = target->fragment_impl();
    fragment->InvalidateForRedraw();
    fragment->InvalidateForSubtreeProperty();
    if (target == content.get()) break;
  }
  RETURN_UNDEFINED();
}

// The function takes three parameters, element, event name and event type. When
// element does not have any corresponding event binding, return lepus::Value().
// Otherwise return a event object, where event contains name, type, jsFunction,
// lepusFunction and piperEventContent. The event must contain name and type,
// and may contain only one of jsFunction, lepusFunction and piperEventContent.
RENDERER_FUNCTION_CC(FiberGetEvent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_EVENT);
  // parameter size >= 3
  // [0] RefCounted -> element
  // [1] String -> event name
  // [2] String -> event type
  CHECK_ARGC_GE(FiberGetEvent, 3);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberGetEvent);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, String, FiberGetEvent);
  constexpr const static char* kGlobalBind = "global-bindEvent";

  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  // Get element.
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  // Get event type.
  const auto& type = arg2->StdString();

  // Get events according to the event type.
  const auto& events = type == kGlobalBind
                           ? element->data_model()->global_bind_events()
                           : element->data_model()->static_events();

  // Return lepus::Value() if not find the event with event name.
  auto iter = events.find(arg1->String());
  if (iter == events.end()) {
    RETURN_UNDEFINED();
  }
  // Return lepus::Value() if event type not the same as required type.
  if (iter->second->type().str() != type) {
    RETURN_UNDEFINED();
  }

  RETURN(iter->second->ToLepusValue());
}

// The function takes one parameter, element. When element does not have any
// event binding, return lepus::Value(). Otherwise return a
// Record<eventName:String, Array<event:Object>>, where event contains name,
// type, jsFunction, lepusFunction and piperEventContent. The event must contain
// name and type, and may contain only one of jsFunction, lepusFunction and
// piperEventContent.
RENDERER_FUNCTION_CC(FiberGetEvents) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_EVENTS);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetEvents, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  const auto& event = element->data_model()->static_events();
  const auto& global_event = element->data_model()->global_bind_events();

  if (event.empty() && global_event.empty()) {
    RETURN_UNDEFINED();
  }

  const static auto& merge_event = [](const EventMap& event,
                                      lepus::Value& result) {
    for (const auto& e : event) {
      fml::RefPtr<lepus::CArray> ary;
      if (result.Contains(e.first)) {
        ary = result.GetProperty(e.first).Array();
      } else {
        ary = lepus::CArray::Create();
        result.SetProperty(e.first, lepus::Value(ary));
      }
      ary->emplace_back(e.second->ToLepusValue());
    }
  };
  lepus::Value result = lepus::Value(lepus::Dictionary::Create());

  merge_event(event, result);
  merge_event(global_event, result);

  RETURN(result);
}

RENDERER_FUNCTION_CC(FiberSetID) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_ID);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] String|undefined -> id
  CHECK_ARGC_GE(FiberSetID, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSetID);
  CONVERT_ARG(arg1, 1);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetID);
  if (arg1->IsString()) {
    element->SetIdSelector(arg1->String());
  } else {
    element->SetIdSelector(base::String());
  }

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetID) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ID);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetID, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  RETURN(lepus::Value(element->GetIdSelector()));
}

RENDERER_FUNCTION_CC(FiberAddDataset) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ADD_DATA_SET);
  // parameter size = 3
  // [0] RefCounted -> element
  // [1] String -> key
  // [2] any -> value
  CHECK_ARGC_GE(FiberAddDataset, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberAddDataset);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberAddDataset);
  CONVERT_ARG(arg2, 2);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberAddDataset);
  auto self = GET_TASM_POINTER();
  bool deep_convert =
      self->page_proxy()->element_manager()->GetEnableParallelElement();
  element->AddDataset(arg1->String(), arg2->ToLepusValue(deep_convert));

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetDataset) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_DATA_SET);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] any -> dataset
  CHECK_ARGC_GE(FiberSetDataset, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberSetDataset);
  CONVERT_ARG(arg1, 1);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CHECK_ILLEGAL_ATTRIBUTE_CONFIG(element, FiberSetDataset);
  auto self = GET_TASM_POINTER();
  bool deep_convert =
      self->page_proxy()->element_manager()->GetEnableParallelElement();
  element->SetDataset(arg1->ToLepusValue(deep_convert));

  ON_NODE_MODIFIED(element);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetDataset) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_DATA_SET);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetDataset, 1);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  const auto& data_map = element->dataset();
  auto dict = lepus::Dictionary::Create();
  for (const auto& pair : data_map) {
    dict->SetValue(pair.first, pair.second);
  }
  RETURN(lepus::Value(std::move(dict)));
}

RENDERER_FUNCTION_CC(FiberGetDataByKey) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_DATA_BY_KEY);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] String -> key
  CHECK_ARGC_GE(FiberGetDataByKey, 2);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberGetDataByKey);

  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  const auto& data_map = element->dataset();

  auto iter = data_map.find(arg1->String());
  if (iter == data_map.end()) {
    RETURN_UNDEFINED();
  }

  RETURN(lepus::Value(iter->second));
}

RENDERER_FUNCTION_CC(FiberGetComponentID) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_COMPONENT_ID);
  // parameter size = 1
  // [0] RefCounted -> component element
  CHECK_ARGC_GE(FiberGetComponentID, 1);
  CONVERT_ARG(arg0, 0);

  // If arg0 is not RefCounted, return lepus::Value()
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED()
  }

  // If element is not component, return lepus::Value()
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  if (!element->is_component()) {
    RETURN_UNDEFINED()
  }

  auto component =
      fml::static_ref_ptr_cast<ComponentElement>(arg0->RefCounted());
  RETURN(lepus::Value(component->component_id()));
}

RENDERER_FUNCTION_CC(FiberUpdateComponentID) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_UPDATE_COMPONENT_ID);
  // parameter size = 2
  // [0] RefCounted -> component element
  // [1] String -> component id
  CHECK_ARGC_GE(FiberUpdateComponentID, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberUpdateComponentID);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String,
                                        FiberUpdateComponentID);

  auto component =
      fml::static_ref_ptr_cast<ComponentElement>(arg0->RefCounted());
  component->set_component_id(arg1->String());
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberUpdateListCallbacks) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_UPDATE_LIST_CALLBACKS);
  // parameter size >= 3
  // [0] RefCounted -> list element
  // [1] Function -> component_at_index callback
  // [2] Function -> enqueue_component callback
  // [3] Function -> component_at_indexes callback
  CHECK_ARGC_GE(FiberUpdateListCallbacks, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberUpdateListCallbacks);
  CONVERT_ARG(arg1, 1);
  CONVERT_ARG(arg2, 2);
  lepus::Value component_at_indexes;
  if (argc > 3) {
    CONVERT_ARG(arg3, 3);
    component_at_indexes = *arg3;
  }
  auto element = GetComposeContentOrFiberElementFromValue(*arg0);
  if (!element || !element->is_list()) {
    ElementAPIError(
        "FiberUpdateListCallbacks requires a List Element or Compose List "
        "handle");
    RETURN_UNDEFINED();
  }
  auto* list_element = static_cast<ListElement*>(element.get());
  list_element->set_tasm(GET_TASM_POINTER());
  list_element->UpdateCallbacks(*arg1, *arg2, component_at_indexes);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberSetCSSId) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_CSS_ID);
  auto* self = GET_TASM_POINTER();
  // parameter size = 2
  // [0] RefCounted|Array<RefCounted> -> element(s)
  // [1] Number -> css_id
  // [2] String|Undefined -> optional, entry_name

  CHECK_ARGC_GE(FiberSetCSSId, 2);
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberSetCSSId);
  std::string entry_name = tasm::DEFAULT_ENTRY_NAME;
  bool has_entry_name = false;
  if (argc > 2) {
    CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, String, FiberSetCSSId);
    entry_name = arg2->StdString();
    has_entry_name = !entry_name.empty();
  }

  std::shared_ptr<CSSStyleSheetManager> style_sheet_manager =
      self->style_sheet_manager(entry_name);
  auto looper = [style_sheet_manager, arg1, has_entry_name, entry_name](
                    const lepus::Value& key, const lepus::Value& value) {
    if (!value.IsRefCounted()) {
      ElementAPIError(
          "FiberSetCSSId params 0 type should use RefCounted or "
          "array of RefCounted");
      return;
    }

    auto element = fml::static_ref_ptr_cast<Element>(value.RefCounted());
    element->set_style_sheet_manager(style_sheet_manager);
    if (has_entry_name) {
      element->set_entry_name(base::String(entry_name));
    }
    // For Lynx SDK's version < 2.17, when `ComponentElement` executes
    // `FiberSetCSSId`, it changes the `component_css_id_` of `ComponentElement`
    // instead of `css_id_`, which does not meet expectations. Since this API is
    // currently only in RL3.0, and RL3.0 does not depend on `ComponentElement`
    // before this, a break will be introduced in versions >= 2.17. After this
    // update, when `ComponentElement` executes `FiberSetCSSId`, it will change
    // the `css_id_` of `ComponentElement`.
    element->SetCSSID(static_cast<int32_t>(arg1->Number()));
  };

  if (arg0->IsArrayOrJSArray()) {
    tasm::ForEachLepusValue(*arg0, std::move(looper));
  } else {
    looper(lepus::Value(), *arg0);
  }
  RETURN_UNDEFINED();
}

// Timing related
// Generate a new pipelineOptions,
// which will contain a pipelineID as a unique identifier.
// This pipelineID can be used later for timing measurements.
// The generated pipelineOptions will need to be flushed
// by invoking FiberFlushElementTree.
RENDERER_FUNCTION_CC(GeneratePipelineOptions) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, GENERATE_PIPELINE_OPTIONS);
  RETURN(PipelineOptionsToLepusValue(std::make_shared<PipelineOptions>()));
}

// OnPipelineStart method needs to be called at the very
// beginning of the pipeline.
// Generally, the pipelineOptions generated by GeneratePipelineOptions
// can be immediately used to call OnPipelineStart.
RENDERER_FUNCTION_CC(OnPipelineStart) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ON_PIPELINE_START);
  // parameter size = 1
  // [0] String -> pipeline id
  // [1] String -> pipeline origin

  CHECK_ARGC_GE(OnPipelineStart, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, OnPipelineStart);

  const auto& pipeline_id = arg0->StdString();
  const auto us_timestamp = base::CurrentSystemTimeMicroseconds();
  std::string pipeline_origin;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(arg1, 1, String, OnPipelineStart);
    pipeline_origin = arg1->StdString();
  }

  GET_TASM_POINTER()->GetDelegate().OnPipelineStart(
      pipeline_id, pipeline_origin, us_timestamp);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(BindPipelineIDWithTimingFlag) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, BIND_PIPELINE_ID_WITH_TIMING_FLAG);
  // parameter size = 2
  // [0] String -> pipeline id
  // [1] String -> timing flag

  CHECK_ARGC_EQ(BindPipelineIDWithTimingFlag, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, BindPipelineIDWithTimingFlag);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, BindPipelineIDWithTimingFlag);
  const auto& pipeline_id = arg0->StdString();
  const auto& timing_flag = arg1->StdString();

  GET_TASM_POINTER()->GetDelegate().BindPipelineIDWithTimingFlag(pipeline_id,
                                                                 timing_flag);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(MarkTiming) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, MARK_TIMING);
  // parameter size = 2
  // [0] String -> pipeline id
  // [1] String -> timing key
  CHECK_ARGC_EQ(MarkTiming, 2);

  CONVERT_ARG_AND_CHECK(arg0, 0, String, MarkTiming);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, MarkTiming);
  const auto& pipeline_id = arg0->StdString();
  const auto& timing_key = arg1->StdString();

  tasm::TimingCollector::Scope<TemplateAssembler::Delegate> scope(
      &GET_TASM_POINTER()->GetDelegate(), pipeline_id);

  static const base::NoDestructor<std::unordered_set<std::string>> native_keys{
      {tasm::timing::kMtsRenderStart, tasm::timing::kMtsRenderEnd}};
  if (native_keys->find(timing_key) != native_keys->end()) {
    tasm::TimingCollector::Instance()->Mark(timing_key);
  } else {
    tasm::TimingCollector::Instance()->MarkFrameworkTiming(timing_key);
  }
  RETURN_UNDEFINED();
}

// The addTimingListener will be a no-op implementation in the lepus runtime.
RENDERER_FUNCTION_CC(AddTimingListener) { RETURN_UNDEFINED(); }

RENDERER_FUNCTION_CC(FiberResolveElementSubtree) {
  CHECK_ARGC_GE(FiberResolveElementSubtree, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberResolveElementSubtree);
  if (arg0->RefCounted()->GetRefType() != lepus::RefType::kElement &&
      arg0->RefCounted()->GetRefType() !=
          lepus::RefType::kComposeElementHandle) {
    ElementAPIError(
        "ResolveElementSubtree requires an Element or Compose handle");
    RETURN_UNDEFINED();
  }
  auto element = GetComposeMountRootOrFiberElementFromValue(*arg0);
  auto* manager = GET_TASM_POINTER()->page_proxy()->element_manager().get();
  if (!element || element->element_manager() != manager ||
      element->will_destroy() || element->IsDetached() ||
      !element->EnableLayoutInElementMode()) {
    ElementAPIError(
        "ResolveElementSubtree requires an attached layout-in-element subtree");
    RETURN_UNDEFINED();
  }
  bool prepare_for_layout = false;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Bool,
                                          FiberResolveElementSubtree);
    prepare_for_layout = arg1->Bool();
  }
  // Do not enter OnPatchFinish or mutate its PipelineOptions: this work belongs
  // to the current layout, and must be ready before a nested measure returns.
  manager->ResolveSubtreeForLayout(element.get(), prepare_for_layout);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberFlushElementTree) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_FLUSH_ELEMENT_TREE);
  // parameter size >= 0
  // [0] RefCounted -> element, flush the tree with the element as the root node
  // [1] Object -> options

  // If argc >= 1, convert arg0 to element.
  Element* element = nullptr;
  if (argc >= 1) {
    CONVERT_ARG(arg0, 0);
    if (arg0->IsRefCounted()) {
      // A Compose subtree includes its physical Modifier wrappers. Lazy item
      // commits still pass raw list-item roots with their own operation IDs.
      element = GetComposeMountRootOrFiberElementFromValue(*arg0).get();
      if (!element) {
        ElementAPIError(
            "FiberFlushElementTree requires an Element or Compose handle");
        RETURN_UNDEFINED();
      }
    }
  }

  bool trigger_data_updated = false;
  PipelineOptions::ListItemUpdate list_item_update{};
  // If argc >= 2, get PipelineOptions from arg1.
  // The options->triggerLayout's default value is true, set it to false if do
  // need call DispatchLayoutUpdates. The options->operationID's default value
  // is 0, if call __FiberFlushElementTree in componentAtIndex, please set
  // operationID to the value passed in componentAtIndex.

  // Acquire Current Pipeline Option from TASM;
  // It's no need to get from lepus args;
  auto self = GET_TASM_POINTER();

  std::shared_ptr<PipelineOptions> current_option = nullptr;
  // List items must finish their own patch before another item overwrites the
  // completion metadata. Keep the enclosing scripting pipeline unchanged.
  if (!(element && element->is_list_item()) &&
      self->GetCurrentPipelineContext() != nullptr) {
    current_option = self->GetCurrentPipelineContext()->GetOptions();
  } else {
    current_option = std::make_shared<PipelineOptions>();
  }
  // TODO(kechenglong): get pipeline_id from lepus arg1
  auto top_pipeline_id = tasm::TimingCollector::Instance()->GetTopPipelineID();
  if (!top_pipeline_id.empty()) {
    current_option->pipeline_id = top_pipeline_id;
  }

  bool is_empty_patch = false;
  if (argc >= 2) {
    CONVERT_ARG(arg1, 1);
    if (arg1->IsObject()) {
      BASE_STATIC_STRING_DECL(kPipelineOptions, "pipelineOptions");
      if (arg1->Contains(kPipelineOptions) &&
          arg1->GetProperty(kPipelineOptions).IsObject()) {
        const auto& table = arg1->GetProperty(kPipelineOptions);
        current_option->pipeline_id =
            table.GetProperty(BASE_STATIC_STRING(kPipelineID)).StdString();
        current_option->pipeline_origin =
            table.GetProperty(BASE_STATIC_STRING(kPipelineOrigin)).StdString();
        current_option->need_timestamps =
            table.GetProperty(BASE_STATIC_STRING(kPipelineNeedTimestamps))
                .Bool();
      }

      BASE_STATIC_STRING_DECL(kTriggerLayout, "triggerLayout");
      if (arg1->Contains(kTriggerLayout)) {
        current_option->trigger_layout_ =
            arg1->GetProperty(kTriggerLayout).Bool();
      }

      BASE_STATIC_STRING_DECL(kOperationID, "operationID");
      if (arg1->Contains(kOperationID)) {
        current_option->operation_id =
            static_cast<int64_t>(arg1->GetProperty(kOperationID).Number());
        list_item_update.operation_id = current_option->operation_id;
      }

      // the elementID is used for the list on multi-thread mode
      BASE_STATIC_STRING_DECL(kElementID, "elementID");
      if (arg1->Contains(kElementID)) {
        current_option->list_comp_id_ =
            static_cast<int>(arg1->GetProperty(kElementID).Number());
        list_item_update.item_id = current_option->list_comp_id_;
      }

      BASE_STATIC_STRING_DECL(kOperationIDs, "operationIDs");
      if (arg1->Contains(kOperationIDs)) {
        const auto& operationIDs = arg1->GetProperty(kOperationIDs);
        if (operationIDs.IsArray()) {
          ForEachLepusValue(operationIDs,
                            [&current_option](const lepus::Value& key,
                                              const lepus::Value& value) {
                              if (value.IsNumber()) {
                                current_option->operation_ids_.emplace_back(
                                    static_cast<int64_t>(value.Number()));
                              }
                            });
        }
      }

      BASE_STATIC_STRING_DECL(kElementIDs, "elementIDs");
      if (arg1->Contains(kElementIDs)) {
        const auto& elementIDs = arg1->GetProperty(kElementIDs);
        if (elementIDs.IsJSArray()) {
          ForEachLepusValue(elementIDs,
                            [&current_option](const lepus::Value& key,
                                              const lepus::Value& value) {
                              if (value.IsNumber()) {
                                current_option->list_item_ids_.emplace_back(
                                    static_cast<int>(value.Number()));
                              }
                            });
        }
      }

      BASE_STATIC_STRING_DECL(kListID, "listID");
      if (arg1->Contains(kListID)) {
        current_option->list_id_ =
            static_cast<int>(arg1->GetProperty(kListID).Number());
        list_item_update.list_id = current_option->list_id_;
      }

      // TODO(dingwang.wxx): Remove this logic by using timing api to record the
      // rendering time of list item in FE framework.
      static bool enable_report =
          LynxEnv::GetInstance().EnableReportListItemLifeStatistic();
      auto self = GET_TASM_POINTER();
      if (enable_report && self->EnableEventReporter()) {
        current_option->enable_report_list_item_life_statistic_ = true;
        BASE_STATIC_STRING_DECL(kListItemLifeOption, "listItemLifeOption");
        if (arg1->Contains(kListItemLifeOption)) {
          const auto& list_item_life_option =
              arg1->GetProperty(kListItemLifeOption);
          if (list_item_life_option.IsObject()) {
            BASE_STATIC_STRING_DECL(kStartRenderTime, "startRenderTime");
            BASE_STATIC_STRING_DECL(kEndRenderTime, "endRenderTime");
            if (list_item_life_option.Contains(kStartRenderTime) &&
                list_item_life_option.Contains(kEndRenderTime)) {
              current_option->list_item_life_option_
                  .start_render_time_ = static_cast<uint64_t>(
                  list_item_life_option.GetProperty(kStartRenderTime).Number());
              current_option->list_item_life_option_
                  .end_render_time_ = static_cast<uint64_t>(
                  list_item_life_option.GetProperty(kEndRenderTime).Number());
            }
          }
        }
      }

      BASE_STATIC_STRING_DECL(kTimingFlag, "__lynx_timing_flag");
      if (arg1->Contains(kTimingFlag)) {
        const auto& timing_flag = arg1->GetProperty(kTimingFlag).StdString();
        if (!timing_flag.empty()) {
          current_option->need_timestamps = true;
          self->GetDelegate().BindPipelineIDWithTimingFlag(
              current_option->pipeline_id, timing_flag);
        }
      }

      BASE_STATIC_STRING_DECL(kReloadTemplate, "reloadTemplate");
      if (arg1->Contains(kReloadTemplate)) {
        current_option->is_reload_template =
            (arg1->GetProperty(kReloadTemplate).Bool());
        current_option->need_timestamps |= current_option->is_reload_template;
      }

      auto kNativeUpdateDataOrder_str =
          BASE_STATIC_STRING(kNativeUpdateDataOrder);
      if (arg1->Contains(kNativeUpdateDataOrder_str)) {
        current_option->native_update_data_order_ =
            (arg1->GetProperty(kNativeUpdateDataOrder_str).Number());
      }

      BASE_STATIC_STRING_DECL(kTriggerDataUpdated, "triggerDataUpdated");
      if (arg1->Contains(kTriggerDataUpdated)) {
        trigger_data_updated = arg1->GetProperty(kTriggerDataUpdated).Bool();
      }

      BASE_STATIC_STRING_DECL(kEmptyPatch, "emptyPatch");
      if (arg1->Contains(kEmptyPatch)) {
        is_empty_patch = arg1->GetProperty(kEmptyPatch).Bool() &&
                         self->GetPageConfig()->GetEnableSkipEmptyPatch();
      }

      BASE_STATIC_STRING_DECL(kListReuseNotification, "listReuseNotification");
      if (arg1->Contains(kListReuseNotification)) {
        const auto& notification_value =
            arg1->GetProperty(kListReuseNotification);
        if (notification_value.IsObject()) {
          BASE_STATIC_STRING_DECL(kListElement, "listElement");
          BASE_STATIC_STRING_DECL(kItemKey, "itemKey");
          if (notification_value.Contains(kListElement) &&
              notification_value.Contains(kItemKey)) {
            const auto& list_value =
                notification_value.GetProperty(kListElement);
            const auto& item_key_value =
                notification_value.GetProperty(kItemKey);
            if (list_value.IsRefCounted() && item_key_value.IsString()) {
              ListElement* list_element =
                  fml::static_ref_ptr_cast<ListElement>(list_value.RefCounted())
                      .get();
              if (list_element != nullptr) {
                list_element->NotifyListReuseNode(fml::RefPtr<Element>(element),
                                                  item_key_value.String());
              }
            }
          }
        }
      }

      BASE_STATIC_STRING_DECL(kAsyncFlush, "asyncFlush");
      if (arg1->Contains(kAsyncFlush) &&
          arg1->GetProperty(kAsyncFlush).Bool()) {
        if (element) {
          element->AsyncResolveSubtreeProperty();
        }
        EXEC_EXPR_FOR_INSPECTOR({
          auto* observer = self->page_proxy()
                               ->element_manager()
                               ->inspector_element_observer();
          if (observer != nullptr) {
            observer->OnFiberFlushElementTree();
          }
        });
        RETURN_UNDEFINED();
      }
    }

    BASE_STATIC_STRING_DECL(kOnLayoutReady, "onLayoutReady");
    if (!is_empty_patch) {
      if (auto on_layout_ready = arg1->GetProperty(kOnLayoutReady);
          on_layout_ready.IsCallable()) {
        GET_TASM_POINTER()->RegisterOnLayoutReadyHook(
            [context = LEPUS_CONTEXT(), hook = on_layout_ready]() mutable {
              context->CallClosure(hook);
            });
      }
    }
  }

  tasm::TimingCollector::Scope<TemplateAssembler::Delegate> scope(
      &self->GetDelegate(), current_option);
  if (current_option->is_reload_template) {
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kCreateVdomEnd);
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kMtsRenderEnd);
  }

  // TODO(nihao.royal): use `enable_unified_pixel_pipeline` to switch multi
  // behaviours. After `RunPixelPipeline` is unified, we may remove the
  // redundant logic here.
  if (current_option->enable_unified_pixel_pipeline) {
    if (self->page_proxy()->element_manager()->IsLayoutInElementModeOn() &&
        list_item_update.list_id != 0 && list_item_update.item_id != 0 &&
        list_item_update.operation_id != 0) {
      auto* list = self->page_proxy()->element_manager()->node_manager()->Get(
          list_item_update.list_id);
      if (list && list->DisableListPlatformImplementation()) {
        current_option->list_item_updates_.push_back(list_item_update);
        // Both painting and C++ list completion consume this batch after
        // layout. Do not also publish the last binding through the scalar path.
        current_option->list_id_ = 0;
        current_option->list_comp_id_ = 0;
        current_option->operation_id = 0;
      }
    }
    if (!is_empty_patch) {
      const int32_t incoming_target_node =
          element ? element->impl_id() : PipelineOptions::kInvalidTargetNodeId;
      // kInvalidTargetNodeId can mean either no target yet or an existing root
      // resolve request. Use resolve_requested to distinguish these states.
      const bool had_resolve_request = current_option->resolve_requested;
      current_option->resolve_requested = true;
      current_option->target_node =
          had_resolve_request
              ? MergeResolveTarget(self, current_option->target_node, element)
              : incoming_target_node;
    }
    current_option->need_trigger_data_updated_ |= trigger_data_updated;
  } else {
    self->page_proxy()->element_manager()->OnPatchFinish(current_option,
                                                         element);

    // Currently, only client updateData, client resetData, and JS root
    // component setData updates trigger the OnDataUpdated callback, and only
    // when the page has actually changed. Other data updates, such as client
    // reloadTemplate and JS child components setData, do not trigger
    // OnDataUpdated. In order to align with this logic, the timing of
    // OnDataUpdated is moved to the end of FiberFlushElementTree, and it is
    // controlled by LepusRuntime through triggerDataUpdated.
    if (trigger_data_updated) {
      self->GetDelegate().OnDataUpdated();
    }
  }
  TRACE_EVENT_INSTANT(LYNX_TRACE_CATEGORY, FIBER_FLUSH_ELEMENT_TREE_END,
                      [&current_option](perfetto::EventContext ctx) {
                        // Add an additional `flow_id` parameter to link the
                        // corresponding `paintEnd` trace event.
                        ctx.event()->add_flow_ids(TRACE_FLOW_ID());
                        ctx.event()->add_debug_annotations(
                            PIPELINE_ID, current_option->pipeline_id);
                      });
  EXEC_EXPR_FOR_INSPECTOR({
    auto* observer =
        self->page_proxy()->element_manager()->inspector_element_observer();
    if (observer != nullptr) {
      observer->OnFiberFlushElementTree();
    }
  });
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberOnLifecycleEvent) {
  // parameter size = 1
  // [0] Array -> component event info
  CHECK_ARGC_GE(FiberOnLifecycleEvent, 1);
  CONVERT_ARG(arg0, 0);
  // TODO(liyanbo): refact this use event api.
  GET_TASM_POINTER()->GetDelegate().OnLifecycleEvent(*arg0);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberElementFromBinary) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ELEMENT_FROM_BINARY);
  // parameter size >= 2
  // [0] String -> template id
  // [1] Number -> component id
  CHECK_ARGC_GE(FiberElementFromBinary, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, String,
                                        FiberElementFromBinary);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number,
                                        FiberElementFromBinary);

  std::string entry_name = tasm::DEFAULT_ENTRY_NAME;
  if (argc >= 3) {
    CONVERT_ARG(arg2, 2);
    if (arg2->IsString()) {
      entry_name = arg2->StdString();
    }
  }

  const auto& self = GET_TASM_POINTER();
  const auto& entry = self->FindEntry(entry_name);
  auto node_ary =
      entry->ElementFromBinary(arg0->StdString(), arg1->Int64(),
                               self->page_proxy()->element_manager().get());

  // Call manager->PrepareNodeForInspector to init inspector attr for the
  // element tree.
  EXEC_EXPR_FOR_INSPECTOR(
      auto* manager = self->page_proxy()->element_manager().get();
      if (manager->GetDevToolFlag() && manager->IsDomTreeEnabled()) {
        tasm::ForEachLepusValue(
            node_ary, [manager](const auto& index, const auto& value) {
              std::function<void(Element*)> prepare_node_f =
                  [manager, &prepare_node_f](Element* element) {
                    manager->PrepareNodeForInspector(element);
                    for (const auto& child : element->children()) {
                      prepare_node_f(child.get());
                    }
                  };
              prepare_node_f(
                  fml::static_ref_ptr_cast<Element>(value.RefCounted()).get());
            });
      });

  RETURN(node_ary);
}

RENDERER_FUNCTION_CC(FiberElementFromBinaryAsync) {
  // TODO(songshourui.null): impl this later
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberQueryComponent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_QUERY_COMPONENT);
  // supporting usage: QueryComponent(url, (result) => {});
  auto* tasm = GET_TASM_POINTER();
  CHECK_ARGC_GE(FiberQueryComponent, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, String, FiberQueryComponent);
  const auto& url = arg0->StdString();
  lepus::Value callback;
  if (argc >= 2) {
    CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Callable,
                                          FiberQueryComponent);
    callback = *arg1;
  }

  auto entry = tasm->RequireTemplateEntry(nullptr, url, callback);
  if (entry) {
    auto dictionary = lepus::Dictionary::Create();
    dictionary->SetValue(BASE_STATIC_STRING(lazy_bundle::kEvalResult),
                         entry->GetBinaryEvalResult());
    return lepus::Value(std::move(dictionary));
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberQuerySelector) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_QUERY_SELECTOR);
  CHECK_ARGC_GE(FiberQuerySelector, 3);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberQuerySelector);
  NodeSelectOptions options(NodeSelectOptions::IdentifierType::CSS_SELECTOR,
                            arg1->StdString());
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Object, FiberQuerySelector);
  BASE_STATIC_STRING_DECL(kOnlyCurrentComponent, "onlyCurrentComponent");
  auto only_current_component = arg2->GetProperty(kOnlyCurrentComponent);
  options.only_current_component =
      only_current_component.IsBool() ? only_current_component.Bool() : true;
  auto result = tasm::FiberElementSelector::Select(element.get(), options);
  if (result.Success()) {
    RETURN(lepus::Value(fml::RefPtr<Element>(result.GetOneNode())));
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberUpdateComponentInfo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_UPDATE_COMPONENT_INFO);
  // parameter size = 2
  // [0] RefCounted -> component element
  // [1] Object -> component info
  CHECK_ARGC_GE(FiberUpdateComponentInfo, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberUpdateComponentID);
  CONVERT_ARG(arg1, 1);

  auto component =
      fml::static_ref_ptr_cast<ComponentElement>(arg0->RefCounted());
  if (!arg1->IsObject()) {
    LOGW("FiberUpdateComponentInfo failed since the input info is not object");
    RETURN_UNDEFINED();
  }

  tasm::ForEachLepusValue(*arg1, [&component](const auto& key,
                                              const auto& value) {
    constexpr const static char* kComponentID = "componentID";
    constexpr const static char* kComponentName = "name";
    constexpr const static char* kComponentPath = "path";
    constexpr const static char* kComponentEntry = "entry";
    constexpr const static char* kComponentCSSID = "cssID";

    const auto& key_str = key.StdString();

    if (key_str == kComponentID) {
      component->set_component_id(value.String());
    } else if (key_str == kComponentName) {
      component->set_component_name(value.String());
    } else if (key_str == kComponentPath) {
      component->set_component_path(value.String());
    } else if (key_str == kComponentEntry) {
      component->set_entry_name(value.String());
    } else if (key_str == kComponentCSSID) {
      // Currently, the `cssID` in `FiberUpdateComponentInfo` updates the
      // `component_css_id_` of `ComponentElement` rather than `css_id_`. In
      // the future, we will consider adding two new keys to update
      // `component_css_id_` and `css_id_` separately. The behavior
      // corresponding to `cssID` will not change to avoid causing a break.
      component->SetComponentCSSID(value.Number());
    } else if (key_str == kElementConfig) {
      if (value.GetProperty(BASE_STATIC_STRING(kRemoveComponentElement))
              .IsTrue()) {
        component->MarkAsWrapperComponent();
      }
      // TODO(zhouzhitao): Currently, the Component Element is non-standard, and
      // in fact, TTML is given a non-standard behavior based on this
      // non-standard Component Element. In the future, the Component Element is
      // expected to be gradually deprecated, and TTML should also migrate to
      // the standard API. Therefore, for now, this logic will not be added to
      // SetConfig; the standard behavior should be a combination of the two
      // PAPIs.
      if (value.GetProperty(BASE_STATIC_STRING(kIsAsyncFlushRoot)).IsTrue()) {
        component->MarkAsyncFlushRoot(true);
      }
      component->SetConfig(value.ToLepusValue());
    }
  });
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetElementConfig) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ELEMENT_CONFIG);
  // parameter size = 1
  // [0] RefCounted -> element
  CHECK_ARGC_GE(FiberGetElementConfig, 1);
  CONVERT_ARG(arg0, 0);

  // If arg0 is not RefCounted, return lepus::Value()
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED()
  }

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());

  RETURN(element->config());
}

RENDERER_FUNCTION_CC(FiberGetInlineStyle) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_INLINE_STYLE);
  // parameter size = 2
  // [0] RefCounted -> element
  // [1] Number -> css property id
  CHECK_ARGC_GE(FiberGetInlineStyle, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberGetInlineStyle);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number, FiberGetInlineStyle);

  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());

  const auto& inline_styles = element->GetCurrentRawInlineStyles();
  if (inline_styles.has_value()) {
    const auto iterator =
        inline_styles->find(static_cast<CSSPropertyID>(arg1->Number()));
    if (iterator != inline_styles->end()) {
      RETURN(iterator->second);
    }
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberQuerySelectorAll) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_QUERY_SELECTOR);
  CHECK_ARGC_GE(FiberQuerySelectorAll, 3);
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsRefCounted()) {
    RETURN_UNDEFINED();
  }
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberQuerySelectorAll);
  NodeSelectOptions options(NodeSelectOptions::IdentifierType::CSS_SELECTOR,
                            arg1->StdString());
  options.first_only = false;
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Object, FiberQuerySelector);
  BASE_STATIC_STRING_DECL(kOnlyCurrentComponent, "onlyCurrentComponent");
  auto only_current_component = arg2->GetProperty(kOnlyCurrentComponent);
  options.only_current_component =
      only_current_component.IsBool() ? only_current_component.Bool() : true;
  auto result = tasm::FiberElementSelector::Select(element.get(), options);

  auto ary = lepus::CArray::Create();
  for (const auto& c : result.nodes) {
    ary->emplace_back(fml::RefPtr<Element>(c));
  }
  RETURN(lepus::Value(std::move(ary)));
}

RENDERER_FUNCTION_CC(FiberSetLepusInitData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_SET_LEPUS_INIT_DATA);
  // parameter size >= 1
  // [0] Object -> lepus init data
  CHECK_ARGC_GE(FiberSetLepusInitData, 1);
  CONVERT_ARG(arg0, 0);

  auto tasm = GET_TASM_POINTER();
  if (tasm == nullptr) {
    RETURN_UNDEFINED();
  }
  const auto& entry = tasm->FindTemplateEntry(tasm::DEFAULT_ENTRY_NAME);
  if (entry == nullptr) {
    RETURN_UNDEFINED();
  }
  entry->SetLepusInitData(*arg0);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberGetDiffData) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_DIFF_DATA);
  // parameter size >= 2
  // [0] Object -> old data, the current page data
  // [1] Object -> new data, incoming data of updating
  // [2] Object -> options, used as UpdatePageOption
  // Note: This function is used to find the diff keys between old data and new
  // data. The new data will be traversed and the changed keys in the old data
  // will be placed in 'diff_key_array'. The whole data after combining old and
  // new data will be placed in 'new_data' key.
  CHECK_ARGC_GE(FiberGetDiffData, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Object, FiberGetDiffData);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Object, FiberGetDiffData);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Object, FiberGetDiffData);

  BASE_STATIC_STRING_DECL(kReloadTemplate, "reload_template");
  BASE_STATIC_STRING_DECL(kResetPageData, "reset_page_data");
  BASE_STATIC_STRING_DECL(kDiffKeyArray, "diff_key_array");
  BASE_STATIC_STRING_DECL(kUpdateNewData, "new_data");

  auto array = lepus::CArray::Create();
  // find removed keys and set corresponding data to undefined when resetData
  // or reloadTemplate
  auto* tasm = GET_TASM_POINTER();

  lepus::Value data = *arg0;
  lepus::Value newData = *arg1;
  if (tasm &&
      tasm->GetPageConfig()->GetEnableAirDetectRemovedKeysWhenUpdateData() &&
      (arg2->GetProperty(kReloadTemplate).Bool() ||
       arg2->GetProperty(kResetPageData).Bool())) {
    ForEachLepusValue(data,
                      [&data, &array, &newData](const lepus::Value& key,
                                                const lepus::Value& value) {
                        auto key_str = key.String();
                        if (!newData.Contains(key_str) && !value.IsEmpty()) {
                          if ((key_str.str() != kGlobalPropsKey) &&
                              (key_str.str() != kSystemInfo)) {
                            lepus::Value data_value = data.GetProperty(key_str);
                            data_value.SetUndefined();
                            array->push_back(key);
                            data.SetProperty(key_str, data_value);
                          }
                        }
                      });
  }

  // find diff key
  tasm::ForEachLepusValue(newData, [&data, &array](const lepus::Value& key,
                                                   const lepus::Value& value) {
    auto key_str = key.String();
    lepus::Value ret = data.GetProperty(key_str);
    if (!ret.IsEmpty()) {
      if (CheckTableShadowUpdated(ret, value) ||
          value.GetLength() != ret.GetLength()) {
        array->push_back(key);
        data.SetProperty(key_str, value);
      }
    } else {
      array->push_back(key);
      data.SetProperty(key_str, value);
    }
  });

  lepus::Value result = lepus::Value(lepus::Dictionary::Create());
  result.SetProperty(kDiffKeyArray, lepus::Value(std::move(array)));
  result.SetProperty(kUpdateNewData, data);

  RETURN(lepus::Value(result));
}

RENDERER_FUNCTION_CC(FiberGetElementByUniqueID) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_ELEMENT_BY_UNIQUE_ID);
  // parameter size >= 1
  // [0] Number -> element uniqueId
  CHECK_ARGC_GE(FiberGetElementByUniqueID, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number,
                                        FiberGetElementByUniqueID);

  int32_t uniqueId = static_cast<int32_t>(arg0->Int64());
  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();
  auto* element = manager->node_manager()->Get(uniqueId);

  if (element == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(lepus::Value(fml::RefPtr<Element>(element)));
}

RENDERER_FUNCTION_CC(FiberQueryLayoutCoordinates) {
  CHECK_ARGC_EQ(FiberQueryLayoutCoordinates, 4);
  for (int i = 0; i < argc; ++i) {
    if (!argv[i].IsNumber()) {
      ElementAPIError("FiberQueryLayoutCoordinates params should be Number");
      RETURN_UNDEFINED();
    }
  }
  const double query_value = argv[1].Number();
  if (!(query_value >= 0. &&
        query_value <= static_cast<int32_t>(LayoutCoordinatesQuery::kSize)) ||
      query_value != std::trunc(query_value)) {
    RETURN_UNDEFINED();
  }
  auto& manager = GET_TASM_POINTER()->page_proxy()->element_manager();
  const auto query = static_cast<LayoutCoordinatesQuery>(query_value);
  const auto coordinates = QueryLayoutCoordinates(
      manager.get(), static_cast<int32_t>(argv[0].Number()), query,
      argv[2].Number(), argv[3].Number());
  auto result = lepus::Dictionary::Create();
  BASE_STATIC_STRING_DECL(kAttached, "attached");
  result->SetValue(kAttached, coordinates.attached);
  if (query == LayoutCoordinatesQuery::kAttached) {
    RETURN(lepus::Value(result));
  }
  BASE_STATIC_STRING_DECL(kValid, "valid");
  result->SetValue(kValid, coordinates.valid);
  if (!coordinates.valid) {
    RETURN(lepus::Value(result));
  }
  switch (query) {
    case LayoutCoordinatesQuery::kLocalToRoot:
    case LayoutCoordinatesQuery::kLocalToWindow: {
      BASE_STATIC_STRING_DECL(kX, "x");
      BASE_STATIC_STRING_DECL(kY, "y");
      result->SetValue(kX, coordinates.x);
      result->SetValue(kY, coordinates.y);
      break;
    }
    case LayoutCoordinatesQuery::kBoundsInWindow: {
      BASE_STATIC_STRING_DECL(kLeft, "left");
      BASE_STATIC_STRING_DECL(kTop, "top");
      BASE_STATIC_STRING_DECL(kRight, "right");
      BASE_STATIC_STRING_DECL(kBottom, "bottom");
      result->SetValue(kLeft, coordinates.left);
      result->SetValue(kTop, coordinates.top);
      result->SetValue(kRight, coordinates.right);
      result->SetValue(kBottom, coordinates.bottom);
      break;
    }
    case LayoutCoordinatesQuery::kSize: {
      BASE_STATIC_STRING_DECL(kWidth, "width");
      BASE_STATIC_STRING_DECL(kHeight, "height");
      result->SetValue(kWidth, coordinates.width);
      result->SetValue(kHeight, coordinates.height);
      break;
    }
    case LayoutCoordinatesQuery::kAttached:
      break;
  }
  RETURN(lepus::Value(result));
}

RENDERER_FUNCTION_CC(FiberUpdateIfNodeIndex) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_UPDATE_IF_NODE_INDEX);
  // parameter size >= 2
  // [0] RefCounted -> element
  // [1] Number -> if index
  CHECK_ARGC_GE(FiberUpdateIfNodeIndex, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberUpdateIfNodeIndex);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number,
                                        FiberUpdateIfNodeIndex);

  auto element = fml::static_ref_ptr_cast<IfElement>(arg0->RefCounted());
  int32_t index = static_cast<int32_t>(arg1->Int64());
  if (element->is_if()) {
    element->UpdateIfIndex(index);
  }

  RETURN(lepus::Value());
}

RENDERER_FUNCTION_CC(FiberUpdateForChildCount) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_UPDATE_FOR_CHILD_COUNT);
  // parameter size >= 2
  // [0] Object -> origin data
  // [1] Number -> for child count
  CHECK_ARGC_GE(FiberUpdateForChildCount, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted,
                                        FiberUpdateForChildCount);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, Number,
                                        FiberUpdateForChildCount);

  auto element = fml::static_ref_ptr_cast<ForElement>(arg0->RefCounted());
  if (element->is_for()) {
    uint32_t count = static_cast<uint32_t>(arg1->Number());
    element->UpdateChildrenCount(count);
  }

  RETURN(lepus::Value());
}

RENDERER_FUNCTION_CC(LoadLepusChunk) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LOAD_LEPUS_CHUNK);
  // parameter size == 2
  // [0] String -> path of lepus chunk
  // [1] Object -> options
  // return -> boolean
  CHECK_ARGC_GE(LoadLepusChunk, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, LoadLepusChunk);
  CONVERT_ARG_AND_CHECK(arg1, 1, Object, LoadLepusChunk);

  auto* tasm = GET_TASM_POINTER();

  if (tasm == nullptr) {
    RETURN(lepus::Value(false));
  }

  std::string entryName = tasm::DEFAULT_ENTRY_NAME;

  BASE_STATIC_STRING_DECL(kLazyBundleEntry, "dynamicComponentEntry");
  auto template_entry_val = arg1->GetProperty(kLazyBundleEntry);

  if (template_entry_val.IsString()) {
    entryName = template_entry_val.ToString();
  }

  const auto& entry = tasm->FindTemplateEntry(entryName);
  if (entry == nullptr) {
    RETURN(lepus::Value(false));
  }

  bool is_success = entry->LoadLepusChunk(arg0->ToString(), std::move(*arg1));

  RETURN(lepus::Value(is_success));
}

RENDERER_FUNCTION_CC(FiberCreateFrame) {
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, FIBER_CREATE_FRAME);
  // parameter size >= 1
  // [0] Number -> parent component/page's unique id
  // [1] Object|Undefined -> optional info, not used now
  CHECK_ARGC_GE(FiberCreateView, 1);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, Number, FiberCreateFrame);

  auto element =
      GET_TASM_POINTER()->page_proxy()->element_manager()->CreateFiberFrame();
  element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(arg0->Number()));

  uint32_t node_index = 0;
  if (argc > 1) {
    CONVERT_ARG(arg1, 1);
    const auto& nid = arg1->GetProperty(BASE_STATIC_STRING(kNodeIndex));
    if (nid.IsNumber()) {
      node_index = nid.Number();
      element->SetNodeIndex(node_index);
    }
  }
  ON_NODE_CREATE(element);
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY, "nodeIndex", node_index);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateElementWithProperties) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_ELEMENT_WITH_PROPS);
  // parameter description
  CONVERT_ARG(arg0, 0);
  ElementBuiltInTagEnum enum_tag =
      static_cast<ElementBuiltInTagEnum>(arg0->Number());
  if (enum_tag == 0) {
    auto string_type = arg0->String();
    if (string_type.empty()) {
      RenderWarning("Bad builtin string type");
      RETURN_UNDEFINED();
    }
    enum_tag = ElementProperty::ConvertStringTagToEnumTag(string_type);
  }
  if (enum_tag == ElementBuiltInTagEnum::ELEMENT_EMPTY) {
    RETURN_UNDEFINED()
  }
  auto* tasm_pointer = GET_TASM_POINTER();
  auto& manager = tasm_pointer->page_proxy()->element_manager();
  const bool deep_convert = manager->GetEnableParallelElement();
  auto element = manager->CreateFiberElement(enum_tag);
  if (element->is_component() || element->is_page()) {
    element->set_style_sheet_manager(
        tasm_pointer->style_sheet_manager(DEFAULT_ENTRY_NAME));
  }
  if (element->is_list()) {
    static_cast<ListElement*>(element.get())->set_tasm(tasm_pointer);
  }

  // properties array
  CONVERT_ARG(arg1, 1);
  if (!arg1->IsArrayOrJSArray() && !arg1->IsEmpty()) {
    RenderWarning("args[1] is param_bundle, need array or null.");
    RETURN_UNDEFINED();
  }
  if (arg1->IsArrayOrJSArray()) {
    if (arg1->Array()->size() == 7) {
      // [0] String -> id
      // [1] String -> tag
      // [2] String -> class
      // [3] Array  -> event
      // [4] Object -> style
      // [5] Object -> attribute
      // [6] Object -> builtin attribute

      // Handle 1st param: id.
      auto param_0 = arg1->GetProperty(0);
      if (param_0.IsString()) {
        element->SetIdSelector(param_0.String());
      } else if (!param_0.IsEmpty()) {
        RenderWarning("param_bundle[0] is id, need a String or null.");
        RETURN_UNDEFINED();
      }

      // Handle 2nd param: tag.
      auto param_1 = arg1->GetProperty(1);
      if (param_1.IsString()) {
        // PlaceHolder only now.
      } else if (!param_1.IsEmpty()) {
        RenderWarning("param_bundle[1] is tag, need a String or null.");
        RETURN_UNDEFINED();
      }

      // Handle 3rd param: class.
      auto param_2 = arg1->GetProperty(2);
      if (param_2.IsString()) {
        element->OnClassChanged(element->classes(), {param_2.String()});
        element->SetClass(param_2.String());
      } else if (!param_2.IsEmpty()) {
        RenderWarning("param_bundle[2] is class, need a String or null.");
        RETURN_UNDEFINED();
      }

      // Handle 4th param: event.
      auto param_3 = arg1->GetProperty(3);
      if (param_3.IsArrayOrJSArray()) {
        auto callbacks = param_3;
        element->RemoveAllEvents();
        auto* lepus_context = LEPUS_CONTEXT();
        const std::string context_name = lepus_context->name();

        ForEachLepusValue(callbacks, [element, context_name, lepus_context](
                                         const lepus::Value& index,
                                         const lepus::Value& value) {
          BASE_STATIC_STRING_DECL(kName, "name");
          BASE_STATIC_STRING_DECL(kType, "type");
          BASE_STATIC_STRING_DECL(kFunction, "function");

          const auto& name = value.GetProperty(kName);
          const auto& type = value.GetProperty(kType);
          const auto& callback = value.GetProperty(kFunction);

          if (!name.IsString()) {
            LOGW("FiberSetEvents' "
                 << value.Number()
                 << " parameter must contain name, and name must be string.");
          }
          if (!type.IsString()) {
            LOGW("FiberSetEvents' "
                 << value.Number()
                 << " parameter must contain type, and type must be string.");
          }
          if (callback.IsString() || callback.IsCallable() ||
              callback.IsObject()) {
            element->FiberAddEvent(type.String(), name.String(), callback,
                                   context_name, lepus_context);
          } else {
            LOGW("FiberSetEvents' " << value.Number()
                                    << " parameter must contain callback, and "
                                       "callback must be string, callable, or "
                                       "object.");
          }
        });
      } else if (!param_3.IsEmpty()) {
        RenderWarning("param_bundle[3] is event, need an Array or null.");
        RETURN_UNDEFINED();
      }

      // Handle 5th param: style.
      auto param_4 = arg1->GetProperty(4);
      if (param_4.IsObject()) {
        tasm::ForEachLepusValue(param_4, [&element](const lepus::Value& key,
                                                    const lepus::Value& value) {
          auto id = CSSProperty::GetPropertyID(
              base::CamelCaseToDashCase(key.String().str()));
          if (CSSProperty::IsPropertyValid(id)) {
            element->SetStyle(id, value.ToLepusValue());
          }
        });
      } else if (param_4.IsString()) {
        // string style TBD.
      } else if (!param_4.IsEmpty()) {
        RenderWarning(
            "param_bundle[4] is style, need an Object or an Array or null.");
        RETURN_UNDEFINED();
      }

      // Handle 6th param: attribute.
      auto param_5 = arg1->GetProperty(5);
      if (param_5.IsObject()) {
        tasm::ForEachLepusValue(
            param_5, [&element, deep_convert](const lepus::Value& key,
                                              const lepus::Value& value) {
              if (key.IsString()) {
                element->SetAttribute(key.String(),
                                      value.ToLepusValue(deep_convert));
              }
            });
      } else if (!param_5.IsEmpty()) {
        RenderWarning("param_bundle[5] is attribute, need an Object or null.");
        RETURN_UNDEFINED();
      }

      // Handle 7th param: builtin attribute.
      auto param_6 = arg1->GetProperty(6);
      if (param_6.IsObject()) {
        tasm::ForEachLepusValue(param_6, [&element](const lepus::Value& key,
                                                    const lepus::Value& value) {
          if (key.IsNumber()) {
            element->SetBuiltinAttribute(
                static_cast<ElementBuiltInAttributeEnum>(key.Number()), value);
          }
        });
      } else if (!param_6.IsEmpty()) {
        RenderWarning(
            "param_bundle[6] is builtin attribute, need an Object or null.");
        RETURN_UNDEFINED();
      }
    } else {
      RenderWarning("args[1] is param_bundle, need 7 params.");
      RETURN_UNDEFINED();
    }
  }
  CONVERT_ARG(arg2, 2);
  if (!arg2->IsObject() && !arg2->IsEmpty()) {
    RenderWarning("args[2] is options, need object or null.");
    RETURN_UNDEFINED();
  }

  ON_NODE_CREATE(element);
  RETURN(lepus::Value(std::move(element)));
}

RENDERER_FUNCTION_CC(FiberCreateSignal) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_SIGNAL);
  CHECK_ARGC_GE(FiberCreateSignal, 1);
  CONVERT_ARG(arg0, 0);  // init value

  auto signal = fml::MakeRefCounted<Signal>(
      GET_TASM_POINTER()->GetSignalContext(), LEPUS_CONTEXT(), *arg0);

  if (argc >= 2) {
    CONVERT_ARG(arg1, 1);
    if (auto function = arg1->GetProperty(BASE_STATIC_STRING(runtime::kEquals));
        function.IsCallable()) {
      signal->SetCustomEqualFunction(function);
    }
  }

  RETURN(lepus::Value(signal));
}

RENDERER_FUNCTION_CC(FiberWriteSignal) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_WRITE_SIGNAL);
  CHECK_ARGC_GE(FiberCreateSignal, 2);
  CONVERT_ARG(arg0, 0);  // signal or signal array
  CONVERT_ARG(arg1, 1);  // value or value array

  bool skip_compare = false;
  if (argc >= 3) {
    CONVERT_ARG(arg2, 2);
    if (auto skip_compare_value =
            arg2->GetProperty(BASE_STATIC_STRING(runtime::kSkipCompare));
        skip_compare_value.IsBool()) {
      skip_compare = skip_compare_value.Bool();
    }
  }

  if (!arg0->IsRefCounted() && !arg0->IsArrayOrJSArray()) {
    RenderWarning(
        "FiberWriteSignal failed since arg0 is not signal or signal array.");
    RETURN_UNDEFINED();
  }

  GET_TASM_POINTER()->GetSignalContext()->RunUpdates([arg0, arg1,
                                                      skip_compare]() {
    if (arg0->IsRefCounted() &&
        arg0->RefCounted()->GetRefType() == lepus::RefType::kSignal) {
      auto signal = fml::static_ref_ptr_cast<Signal>(arg0->RefCounted());
      signal->MarkSkipCompare(skip_compare);
      signal->SetValue(*arg1);
    } else if (arg0->IsArrayOrJSArray() && arg1->IsArrayOrJSArray()) {
      int32_t index = 0;

      tasm::ForEachLepusValue(*arg0, [&arg1, &index, skip_compare](
                                         const auto& key, const auto& value) {
        if (value.IsRefCounted() &&
            value.RefCounted()->GetRefType() == lepus::RefType::kSignal) {
          auto signal = fml::static_ref_ptr_cast<Signal>(value.RefCounted());
          signal->MarkSkipCompare(skip_compare);
          signal->SetValue(arg1->GetProperty(index));
        } else {
          RenderWarning(
              "FiberWriteSignal failed since %d of arg0 is not signal.", index);
        }
        index++;
      });
    } else {
      RenderWarning(
          "FiberWriteSignal failed since arg0 is not signal or signal array.");
    }
  });

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberReadSignal) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_READ_SIGNAL);
  CHECK_ARGC_GE(FiberCreateSignal, 1);
  CONVERT_ARG(arg0, 0);  // signal or memo

  if (!arg0->IsRefCounted()) {
    RenderWarning("FiberReadSignal failed since arg0 is not signal or memo.");
    RETURN_UNDEFINED();
  }

  if (arg0->RefCounted()->GetRefType() != lepus::RefType::kSignal &&
      arg0->RefCounted()->GetRefType() != lepus::RefType::kMemo) {
    RenderWarning("FiberReadSignal failed since arg0 is not signal or memo.");
    RETURN_UNDEFINED();
  }

  RETURN(fml::static_ref_ptr_cast<Signal>(arg0->RefCounted())->GetValue());
}

RENDERER_FUNCTION_CC(FiberCreateComputation) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_COMPUTATION);
  CHECK_ARGC_GE(FiberCreateComputation, 2);
  CONVERT_ARG(arg0, 0);  // block
  CONVERT_ARG(arg1, 1);  // init value
  CONVERT_ARG(arg2, 2);  // bool value

  auto computation = fml::MakeRefCounted<Computation>(
      GET_TASM_POINTER()->GetSignalContext(), LEPUS_CONTEXT(), *arg0, *arg1,
      arg2->IsTrue(), nullptr);

  RETURN(lepus::Value(computation));
}

RENDERER_FUNCTION_CC(FiberCreateMemo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_MEMO);
  CHECK_ARGC_GE(FiberCreateComputation, 2);
  CONVERT_ARG(arg0, 0);  // block
  CONVERT_ARG(arg1, 1);  // init value

  auto memo = fml::MakeRefCounted<Memo>(GET_TASM_POINTER()->GetSignalContext(),
                                        LEPUS_CONTEXT(), *arg1);

  if (argc >= 3) {
    CONVERT_ARG(arg2, 2);
    if (auto function = arg2->GetProperty(BASE_STATIC_STRING(runtime::kEquals));
        function.IsCallable()) {
      memo->SetCustomEqualFunction(function);
    }
  }

  memo->InitComputation(*arg0);

  RETURN(lepus::Value(memo));
}

RENDERER_FUNCTION_CC(FiberUnTrack) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_UN_TRACK);
  CHECK_ARGC_GE(FiberUnTrack, 1);
  CONVERT_ARG(arg0, 0);  // block

  GET_TASM_POINTER()->GetSignalContext()->MarkUnTrack(true);

  auto value = LEPUS_CONTEXT()->CallClosure(*arg0);

  GET_TASM_POINTER()->GetSignalContext()->MarkUnTrack(false);

  RETURN(value);
}

RENDERER_FUNCTION_CC(FiberRunUpdates) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_RUN_UPDATES);
  CHECK_ARGC_GE(FiberRunUpdates, 1);
  CONVERT_ARG(arg0, 0);  // block

  lepus::Value result;

  GET_TASM_POINTER()->GetSignalContext()->RunUpdates(
      [&result, arg0, context = LEPUS_CONTEXT()]() {
        result = context->CallClosure(*arg0);
      });

  RETURN(result);
}

RENDERER_FUNCTION_CC(FiberCreateScope) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CREATE_SCOPE);
  CHECK_ARGC_GE(FiberCreateScope, 1);
  CONVERT_ARG(arg0, 0);  // block

  auto scope = fml::MakeRefCounted<Scope>(
      GET_TASM_POINTER()->GetSignalContext(), LEPUS_CONTEXT(), *arg0);
  RETURN(scope->ObtainResult());
}

RENDERER_FUNCTION_CC(FiberGetScope) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_GET_SCOPE);

  auto scope = GET_TASM_POINTER()->GetSignalContext()->GetTopScope();

  if (scope == nullptr) {
    RETURN_UNDEFINED();
  }

  RETURN(lepus::Value(fml::RefPtr<BaseScope>(scope)));
}

RENDERER_FUNCTION_CC(FiberCleanUp) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_CLEAN_UP);
  CHECK_ARGC_GE(FiberCleanUp, 1);
  CONVERT_ARG(arg0, 0);  // scope

  if (!arg0->IsRefCounted()) {
    RenderWarning(
        "FiberCleanUp failed since arg0 is not scope/computation/memo.");
    RETURN_UNDEFINED();
  }

  auto ref_counted = arg0->RefCounted();

  switch (ref_counted->GetRefType()) {
    case lepus::RefType::kScope:
      fml::static_ref_ptr_cast<Scope>(arg0->RefCounted())->CleanUp();
      break;
    case lepus::RefType::kComputation:
      fml::static_ref_ptr_cast<Computation>(arg0->RefCounted())->CleanUp();
      break;
    case lepus::RefType::kMemo:
      fml::static_ref_ptr_cast<Memo>(arg0->RefCounted())->CleanUp();
      break;
    default:
      LOGW("FiberCleanUp's first arg can not be cleaned up.");
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberOnCleanUp) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, FIBER_ON_CLEAN_UP);
  CHECK_ARGC_GE(FiberOnCleanUp, 2);
  CONVERT_ARG(arg0, 0);  // scope
  CONVERT_ARG(arg1, 1);  // block

  if (!arg0->IsRefCounted()) {
    RenderWarning(
        "FiberCleanUp failed since arg0 is not scope/computation/memo.");
    RETURN_UNDEFINED();
  }

  if (!arg1->IsCallable()) {
    RenderWarning(
        "FiberCleanUp failed since arg0 is not scope/computation/memo.");
    RETURN_UNDEFINED();
  }

  auto ref_counted = arg0->RefCounted();

  switch (ref_counted->GetRefType()) {
    case lepus::RefType::kScope:
      fml::static_ref_ptr_cast<Scope>(arg0->RefCounted())->OnCleanUp(*arg1);
      break;
    case lepus::RefType::kComputation:
      fml::static_ref_ptr_cast<Computation>(arg0->RefCounted())
          ->OnCleanUp(*arg1);
      break;
    case lepus::RefType::kMemo:
      fml::static_ref_ptr_cast<Memo>(arg0->RefCounted())->OnCleanUp(*arg1);
      break;
    default:
      LOGW("FiberCleanUp's first arg can not be cleaned up.");
  }

  RETURN_UNDEFINED();
}

/* Element API END */

RENDERER_FUNCTION_CC(SetSourceMapRelease) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_SOURCE_MAP_RELEASE);
  CHECK_ARGC_EQ(SendGlobalEvent, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, SetSourceMapRelease);
  LEPUS_CONTEXT()->SetSourceMapRelease(*arg0);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ReportError) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, REPORT_ERROR);
  if (LEPUS_CONTEXT()->IsLepusNGContext()) {
    CHECK_ARGC_GE(ReportError, 1);

    CONVERT_ARG(arg0, 0);
    BASE_STATIC_STRING_DECL(kMessage, "message");
    BASE_STATIC_STRING_DECL(kStack, "stack");
    std::string error_message;
    std::string error_stack;
    if (arg0->IsObject()) {
      error_message = arg0->GetProperty(kMessage).ToString();
      error_stack = arg0->GetProperty(kStack).ToString();
    } else {
      error_message = arg0->ToString();
    }

    int error_code = error::E_MTS_RUNTIME_ERROR;
    int error_level = static_cast<int>(base::LynxErrorLevel::Error);
    if (argc >= 2) {
      CONVERT_ARG_AND_CHECK(arg1, 1, Object, ReportError);
      BASE_STATIC_STRING_DECL(kErrorCode, "errorCode");
      BASE_STATIC_STRING_DECL(kErrorLevel, "errorLevel");
      // compat BTS lynx.reportError.
      BASE_STATIC_STRING_DECL(kLevel, "level");
      BASE_STATIC_STRING_DECL(kWarning, "warning");
      if (arg1->Contains(kErrorCode)) {
        error_code = static_cast<int>(arg1->GetProperty(kErrorCode).Number());
      }
      if (arg1->Contains(kErrorLevel)) {
        error_level = static_cast<int>(arg1->GetProperty(kErrorLevel).Number());
      } else if (arg1->Contains(kLevel)) {
        error_level = arg1->GetProperty(kLevel).String() == kWarning
                          ? static_cast<int>(base::LynxErrorLevel::Warn)
                          : static_cast<int>(base::LynxErrorLevel::Error);
      }
      if (error_level < static_cast<int>(base::LynxErrorLevel::Error) ||
          error_level > static_cast<int>(base::LynxErrorLevel::Warn)) {
        error_level = static_cast<int>(base::LynxErrorLevel::Error);
      }
    }
    LEPUS_CONTEXT()->ReportErrorWithMsg(std::move(error_message),
                                        std::move(error_stack), error_code,
                                        error_level);
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(LynxAddReporterCustomInfo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_ADD_REPORTER_CUSTOM_INFO);
  if (LEPUS_CONTEXT()->IsLepusNGContext()) {
    CHECK_ARGC_GE(LynxAddReporterCustomInfo, 1);

    CONVERT_ARG(arg0, 0);
    std::unordered_map<std::string, std::string> info;
    if (arg0->IsObject()) {
      tasm::ForEachLepusValue(
          *arg0, [&info](const lepus::Value& key, const lepus::Value& value) {
            if (key.IsString() && value.IsString()) {
              info[key.StdString()] = value.StdString();
            }
          });
    }
    if (!info.empty()) {
      LEPUS_CONTEXT()->AddReporterCustomInfo(info);
    }
  }
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(TriggerLepusBridge) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TRIGGER_LEPUS_BRIDGE);
  CHECK_ARGC_GE(TriggerLepusBridge, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, TriggerLepusBridge);

  constexpr const static char* kCallAsync = "call";

  BASE_STATIC_STRING_DECL(kLepusMethod, "lepusMethod");
  BASE_STATIC_STRING_DECL(kEventDetail, "methodDetail");
  BASE_STATIC_STRING_DECL(kEventEntryName, "tasmEntryName");
  BASE_STATIC_STRING_DECL(kLepusUseUIThreadKey, "lepusUseUIThread");
  BASE_STATIC_STRING_DECL(kFromPiper, "fromPiper");

  auto tasm = GET_TASM_POINTER();
  auto dictionary = lepus::Dictionary::Create();
  if (arg0->GetProperty(kLepusUseUIThreadKey).IsTrue()) {
    // When the lepusUseUIThread option is true, it means that we should not
    // switch threads when calling lepusBridge
    dictionary->SetValue(kLepusUseUIThreadKey, true);
  } else {
    BASE_STATIC_STRING_DECL(kUseAirThreadKey, "useAirThread");
    dictionary->SetValue(kUseAirThreadKey, true);
  }
  dictionary->SetValue(kEventDetail, *arg0);
  dictionary->SetValue(kFromPiper, arg0->GetProperty(kFromPiper));
  dictionary->SetValue(kEventEntryName, LEPUS_CONTEXT()->name());
  lepus::Value param(std::move(dictionary));
  auto function_name = arg0->GetProperty(kLepusMethod).StdString();
  function_name = function_name.empty() ? kCallAsync : function_name;
  auto callback_manager = LEPUS_CONTEXT()->GetCallbackManager();
  std::unique_ptr<lepus::Value> callback_closure;
  if (ARGC() == 1) {
    // TODO(songshourui.null): uinify Lepus & LepusNG callbacks.
    if (LEPUS_CONTEXT()->IsLepusNGContext()) {
      constexpr const static auto default_callback =
          [](LEPUSContext* context, LEPUSValue value, int argc,
             LEPUSValue* argv) -> LEPUSValue { return LEPUS_UNDEFINED; };
      constexpr const static char* kCallback = "callback";
      auto context =
          runtime::MTSRuntime::ToQuickContext(LEPUS_CONTEXT())->context();
      callback_closure = lepus::LepusValueFactory(context).CreatePtr(
          LEPUS_NewCFunction(context, default_callback, kCallback, 0));
    } else {
      callback_closure = std::make_unique<lepus::Value>(
          lepus::Closure::Create(lepus::Function::Create()));
    }

  } else {
    CONVERT_ARG_AND_CHECK(arg1, 1, Callable, TriggerLepusBridge);
    callback_closure = std::make_unique<lepus::Value>(*arg1);
  }
  auto current_task_id =
      callback_manager->CacheTask(LEPUS_CONTEXT(), std::move(callback_closure));
  BASE_STATIC_STRING_DECL(kEventCallbackId, "callbackId");
  param.Table()->SetValue(kEventCallbackId, current_task_id);
  tasm->TriggerLepusBridgeAsync(function_name, param, true);
  RETURN_UNDEFINED()
}

RENDERER_FUNCTION_CC(TriggerLepusBridgeSync) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TRIGGER_LEPUS_BRIDGE_ASYNC);
  CHECK_ARGC_GE(TriggerLepusBridge, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, TriggerLepusBridge);

  constexpr const static char* kCallSync = "callSync";
  BASE_STATIC_STRING_DECL(kLepusMethod, "lepusMethod");
  BASE_STATIC_STRING_DECL(kEventDetail, "methodDetail");
  BASE_STATIC_STRING_DECL(kEventEntryName, "tasmEntryName");
  BASE_STATIC_STRING_DECL(kEventComponentId, "componentId");
  auto dictionary = lepus::Dictionary::Create();
  dictionary->SetValue(kEventDetail, *arg0);
  dictionary->SetValue(kEventEntryName, LEPUS_CONTEXT()->name());
  dictionary->SetValue(kEventComponentId, -1);
  lepus::Value param(std::move(dictionary));
  const auto& function_name = arg0->GetProperty(kLepusMethod).StdString();
  auto tasm = GET_TASM_POINTER();
  RETURN(tasm->TriggerLepusBridge(
      function_name.empty() ? kCallSync : function_name, param));
  RETURN_UNDEFINED()
}

RENDERER_FUNCTION_CC(SetTimeout) {
  CHECK_ARGC_GE(SetTimeout, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Callable, SetTimeout);
  int64_t delay = 0;

  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(arg1, 1, Number, SetTimeout);
    delay = arg1->Int64();
  }

  auto callback_manager = LEPUS_CONTEXT()->GetCallbackManager();
  uint32_t task_id = callback_manager->SetTimeOut(
      LEPUS_CONTEXT(), std::make_unique<lepus::Value>(*arg0), delay);
  RETURN(lepus::Value(static_cast<int64_t>(task_id)));
}

RENDERER_FUNCTION_CC(ClearTimeout) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CLEAR_TIMEOUT);
  CHECK_ARGC_GE(ClearTimeout, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, ClearTimeout);

  auto callback_manager = LEPUS_CONTEXT()->GetCallbackManager();
  callback_manager->RemoveTimeTask(static_cast<uint32_t>(arg0->Int64()));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetInterval) {
  CHECK_ARGC_GE(SetInterval, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Callable, SetInterval);
  int64_t delay = 0;
  if (argc > 1) {
    CONVERT_ARG_AND_CHECK(arg1, 1, Number, SetInterval);
    delay = arg1->Int64();
  }

  auto callback_manager = LEPUS_CONTEXT()->GetCallbackManager();
  uint32_t task_id = callback_manager->SetInterval(
      LEPUS_CONTEXT(), std::make_unique<lepus::Value>(*arg0), delay);
  RETURN(lepus::Value(static_cast<int64_t>(task_id)));
}

RENDERER_FUNCTION_CC(ClearTimeInterval) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CLEAR_TIME_INTERVAL);
  CHECK_ARGC_GE(ClearTimeInterval, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, ClearTimeInterval);

  auto callback_manager = LEPUS_CONTEXT()->GetCallbackManager();
  callback_manager->RemoveTimeTask(static_cast<uint32_t>(arg0->Int64()));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(RequestAnimationFrame) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, REQUEST_ANIMATION_FRAME);
  CHECK_ARGC_GE(RequestAnimationFrame, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Callable, RequestAnimationFrame);

  static constexpr int64_t kNanoSecondsPerMilliSecond = 1e+6;

  auto* tasm = GET_TASM_POINTER();
  const std::shared_ptr<AnimationFrameManager> animationFrameManager =
      LEPUS_CONTEXT()->GetAnimationFrameManager();

  auto* context = LEPUS_CONTEXT();
  auto callback = context->WrapAnimationFrameCallback(
      reinterpret_cast<uintptr_t>(&animationFrameManager),
      [animationFrameManager](int64_t frame_start, int64_t frame_end) {
        animationFrameManager->DoFrame(frame_start /
                                       kNanoSecondsPerMilliSecond);
      });
  tasm->GetDelegate().RequestVsync(
      reinterpret_cast<uintptr_t>(&animationFrameManager), std::move(callback));

  uint64_t task_id = animationFrameManager->RequestAnimationFrame(
      LEPUS_CONTEXT(), std::make_unique<lepus::Value>(*arg0));
  RETURN(lepus::Value(task_id));
}

RENDERER_FUNCTION_CC(CancelAnimationFrame) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CANCEL_ANIMATION_FRAME);
  CHECK_ARGC_GE(CancelAnimationFrame, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Number, CancelAnimationFrame);

  auto animationFrameManager = LEPUS_CONTEXT()->GetAnimationFrameManager();
  animationFrameManager->CancelAnimationFrame(
      static_cast<uint32_t>(arg0->Int64()));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(TriggerComponentEvent) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TRIGGER_COMPONENT_EVENT);
  CHECK_ARGC_GE(TriggerComponentEvent, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, String, TriggerComponentEvent);
  CONVERT_ARG_AND_CHECK(arg1, 1, Object, TriggerComponentEvent);

  auto tasm = GET_TASM_POINTER();
  tasm->TriggerComponentEvent(arg0->StdString(), *arg1);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(FiberInvokeMethod) {
  CHECK_ARGC_GE(FiberInvokeMethod, 3);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, FiberInvokeMethod);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, String, FiberInvokeMethod);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg2, 2, Object, FiberInvokeMethod);
  const auto ref_type = arg0->RefCounted()->GetRefType();
  if (ref_type != lepus::RefType::kElement &&
      ref_type != lepus::RefType::kComposeElementHandle) {
    ElementAPIError("FiberInvokeMethod requires an Element or Compose handle");
    RETURN_UNDEFINED();
  }
  auto element = GetComposeContentOrFiberElementFromValue(*arg0);
  if (!element) {
    ElementAPIError("FiberInvokeMethod requires an Element or Compose handle");
    RETURN_UNDEFINED();
  }
  std::string error;
  auto result = element->InvokeMethod(arg1->String(), *arg2, &error);
  if (!error.empty()) ElementAPIError("FiberInvokeMethod: %s", error.c_str());
  RETURN(result);
}

RENDERER_FUNCTION_CC(InvokeUIMethod) {
  CHECK_ARGC_EQ(InvokeUIMethod, 4);

  // arg0 -> element id array | fiber element
  // arg1 -> method name
  // arg2 -> method params
  // arg3 -> callback
  CONVERT_ARG(arg0, 0);
  CONVERT_ARG_AND_CHECK(arg1, 1, String, InvokeUIMethod);
  CONVERT_ARG_AND_CHECK(arg2, 2, Object, InvokeUIMethod);
  CONVERT_ARG_AND_CHECK(arg3, 3, Callable, InvokeUIMethod);

  std::vector<int32_t> element_ids;
  if (arg0->IsArrayOrJSArray() && arg0->GetLength() > 0) {
    tasm::ForEachLepusValue(
        *arg0, [&element_ids](const auto& index, const auto& value) {
          if (value.IsNumber()) {
            element_ids.emplace_back(static_cast<int32_t>(value.Number()));
          }
        });
  } else if (arg0->IsRefCounted()) {
    const auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
    element_ids.push_back(element->impl_id());
  } else {
    RETURN_UNDEFINED();
  }
  auto* tasm = GET_TASM_POINTER();
  tasm->LepusInvokeUIMethod(std::move(element_ids), arg1->StdString(), *arg2,
                            LEPUS_CONTEXT(),
                            std::make_unique<lepus::Value>(*arg3));
  RETURN_UNDEFINED();
}

#if ENABLE_TRACE_PERFETTO
static void HandleProfileNameAndOption(
    int argc, lepus::Value* argv, runtime::MTSRuntime* ctx,
    lynx::perfetto::EventContext& event_context) {
  if (argc < 1) {
    return;
  }
  CONVERT_ARG(arg0, 0);
  if (!arg0->IsString()) {
    return;
  }
  event_context.event()->set_name(arg0->StdString());
  if (argc >= 2) {
    CONVERT_ARG(arg1, 1);
    if (!arg1->IsObject()) {
      return;
    }
    auto args = arg1->GetProperty(BASE_STATIC_STRING(runtime::kArgs));
    if (args.IsObject()) {
      tasm::ForEachLepusValue(
          args,
          [&event_context](const lepus::Value& key, const lepus::Value& value) {
            if (key.IsString() && value.IsString()) {
              event_context.event()->add_debug_annotations(key.StdString(),
                                                           value.StdString());
            }
          });
    }
    auto flow_ids = arg1->GetProperty(BASE_STATIC_STRING(runtime::kFlowIds));
    if (flow_ids.IsArrayOrJSArray()) {
      tasm::ForEachLepusValue(
          flow_ids, [&event_context](const auto& index, const auto& value) {
            if (value.IsNumber()) {
              event_context.event()->add_flow_ids(value.Number());
            }
          });
      return;
    }

    auto flow_id = arg1->GetProperty(BASE_STATIC_STRING(runtime::kFlowId));
    if (flow_id.IsNumber()) {
      event_context.event()->add_flow_ids(flow_id.Number());
    }
  }
}
#endif

RENDERER_FUNCTION_CC(ProfileStart) {
  // parameter size = >= 1
  // [0] trace name -> String
  // optional -> Object {args: {}, flowId: number}
  TRACE_EVENT_BEGIN(
      LYNX_TRACE_CATEGORY_JAVASCRIPT, nullptr,
      [&argc, &argv, &ctx](lynx::perfetto::EventContext event_context) {
        HandleProfileNameAndOption(argc, argv, LEPUS_CONTEXT(), event_context);
      });
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ProfileEnd) {
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY_JAVASCRIPT);
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ProfileMark) {
  // parameter size >= 1
  // [0] trace name -> String
  // optional -> Object {args: {}, flowId: number}
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY_JAVASCRIPT, nullptr,
      [&argc, &argv, &ctx](lynx::perfetto::EventContext event_context) {
        HandleProfileNameAndOption(argc, argv, LEPUS_CONTEXT(), event_context);
      });
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(ProfileFlowId) {
  uint64_t flow_id = TRACE_FLOW_ID();
  return lepus::Value(static_cast<int>(flow_id));
}

RENDERER_FUNCTION_CC(IsProfileRecording) {
#if ENABLE_TRACE_PERFETTO
  return lepus::Value(
      TRACE_EVENT_CATEGORY_ENABLED(LYNX_TRACE_CATEGORY_JAVASCRIPT));
#elif ENABLE_TRACE_SYSTRACE
  return lepus::Value(true);
#else
  return lepus::Value(false);
#endif
}

RENDERER_FUNCTION_CC(ElementAnimate) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, ELEMENT_ANIMATE);
  CHECK_ARGC_GE(ElementAnimate, 2);
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg0, 0, RefCounted, ElementAnimate);
  auto element = fml::static_ref_ptr_cast<Element>(arg0->RefCounted());
  CONVERT_ARG_AND_CHECK_FOR_ELEMENT_API(arg1, 1, ArrayOrJSArray,
                                        ElementAnimate);
  auto* self = GET_TASM_POINTER();
  auto* context = self->GetCurrentPipelineContext();
  auto pipeline_option =
      context ? context->GetOptions() : std::make_shared<PipelineOptions>();
  const bool had_resolve_request = pipeline_option->resolve_requested;
  const auto previous_target = pipeline_option->target_node;
  element->AnimateV2(arg1->ToLepusValue(), pipeline_option,
                     /*allow_uikit=*/GetOSType() == OSType::kIOS);
  if (context && had_resolve_request) {
    // OnFinishUpdateProps selects the animated node. Merge only an existing
    // resolve request; otherwise keep the animated node as the first target.
    pipeline_option->target_node =
        MergeResolveTarget(self, previous_target, element.get());
  }
  RETURN_UNDEFINED();
}

namespace {

[[maybe_unused]] inline bool IsAsciiDigit(char c) {
  return c >= '0' && c <= '9';
}

#ifndef NDEBUG
[[maybe_unused]] void ValidateStyleObjectIdsStringProtocol(
    std::string_view ids_view) {
  DCHECK(ids_view.front() != ' ');
  DCHECK(ids_view.back() != ' ');

  bool previous_was_space = false;
  for (char c : ids_view) {
    DCHECK(c == ' ' || IsAsciiDigit(c));
    DCHECK(!(previous_was_space && c == ' '));
    previous_was_space = (c == ' ');
  }
}
#endif

std::unique_ptr<style::StyleObject*, style::StyleObjectArrayDeleter>
CreateStyleObjectListFromIdsString(std::string_view ids_view,
                                   TemplateAssembler* tasm) {
  // Internal protocol: empty string means reset (nullptr list).
  if (ids_view.empty()) {
    return nullptr;
  }

#ifndef NDEBUG
  // Internal compiler protocol fast path: release builds trust the ids string,
  // while debug builds validate token shape to catch malformed output early.
  ValidateStyleObjectIdsStringProtocol(ids_view);
#endif

  style::StyleObject** global_style_objects =
      tasm->StyleObjectList(DEFAULT_ENTRY_NAME).get();
  DCHECK(global_style_objects);

  size_t ids_count = 1;
  for (char c : ids_view) {
    ids_count += (c == ' ');
  }

  auto style_object_list =
      style::CreateStyleObjectArray(static_cast<int>(ids_count + 1));
  auto* style_object_raw_array = style_object_list.get();
  int idx = 0;

  uint32_t current_id = 0;
  for (char c : ids_view) {
    if (c == ' ') {
      auto* obj = global_style_objects[current_id];
      DCHECK(obj != nullptr);
      obj->AddRef();
      style_object_raw_array[idx++] = obj;
      current_id = 0;
      continue;
    }
    current_id = current_id * 10u + static_cast<uint32_t>(c - '0');
  }
  {
    auto* obj = global_style_objects[current_id];
    DCHECK(obj != nullptr);
    obj->AddRef();
    style_object_raw_array[idx++] = obj;
  }
  style_object_raw_array[idx] = nullptr;
  return style_object_list;
}

}  // namespace

static void ParseSimpleStyleValueToMap(const lepus::Value& key,
                                       const lepus::Value& value, StyleMap& map,
                                       TemplateAssembler* tasm) {
  CSSPropertyID id = kPropertyEnd;
  if (key.IsString()) {
    id = static_cast<CSSPropertyID>(atoi(key.CString()));
  } else {
    id = static_cast<CSSPropertyID>(key.Int32());
  }
  if (id > kPropertyStart && id < kPropertyEnd) {
    if (value.IsJsNull() || value.IsNil()) {
      map[id] = CSSValue();
    } else {
      UnitHandler::Process(id, value.ToLepusValue(), map,
                           tasm->GetPageConfig()->GetCSSParserConfigs());
    }
  }
}

static bool ParseSimpleStyleValue(const CSSPropertyID id,
                                  const lepus::Value& value,
                                  const CSSParserConfigs& configs,
                                  StyleMap* out_styles) {
  if (!out_styles) {
    return false;
  }
  out_styles->clear();
  if (!UnitHandler::Process(id, value, *out_styles, configs)) {
    return false;
  }
  return !out_styles->empty();
}

static style::DynamicStyleObjectRef CreateDynamicStyleObjectFromValue(
    const lepus::Value& value, lynx::tasm::TemplateAssembler* tasm) {
  if (value.IsRefCounted() &&
      value.RefCounted()->GetRefType() == lepus::RefType::kStyleObject) {
    auto* style_object =
        static_cast<style::StyleObject*>(value.RefCounted().get());
    style_object->FromBinary();
    // Internalize the incoming style object into a private dynamic carrier.
    // The dynamic path may mutate this source later, so it must not reuse the
    // original StyleObject instance or its historical element bindings.
    return style::CreateDynamicStyleObjectRef(style_object->Properties());
  }
  if (value.IsString()) {
    StyleMap style_map;
    const auto& configs = tasm->GetPageConfig()->GetCSSParserConfigs();
    auto style_string = value.StringView();
    ParseStyleDeclarationList(
        style_string.data(), static_cast<uint32_t>(style_string.length()),
        [&style_map, &configs](const char* key_start, uint32_t key_length,
                               const char* value_start, uint32_t value_length,
                               bool important) {
          (void)important;
          if (CSSProperty::IsCustomProperty(key_start, key_length)) {
            return;
          }

#ifndef NDEBUG
          CSSStringParser variable_parser{value_start, value_length, configs};
          variable_parser.ParseVariable();
          if (variable_parser.HasMetVarToken()) {
            RenderWarning(
                "SetDynamicStyleObject string input contains unsupported css "
                "variable reference for property %.*s. The frontend should "
                "filter css variables before emitting this path.",
                static_cast<int>(key_length), key_start);
          }
#endif

          auto id = CSSProperty::GetPropertyID(
              base::static_string::GenericCacheKey(key_start, key_length));
          if (!CSSProperty::IsPropertyValid(id)) {
            return;
          }

          UnitHandler::Process(
              id, lepus::Value(base::String(value_start, value_length)),
              style_map, configs);
        });
    return style::CreateDynamicStyleObjectRef(std::move(style_map));
  }
  if (!value.IsObject()) {
    return nullptr;
  }

  StyleMap style_map;
  ForEachLepusValue(value, [&style_map, tasm](const lepus::Value& key,
                                              const lepus::Value& item_value) {
    ParseSimpleStyleValueToMap(key, item_value, style_map, tasm);
  });
  return style::CreateDynamicStyleObjectRef(std::move(style_map));
}

RENDERER_FUNCTION_CC(CreateStyleObject) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "SimpleStyling::CreateStyleObjects");
  CHECK_ARGC_GE(CreateStyleObject, 1);
  CONVERT_ARG_AND_CHECK(arg0, 0, Object, CreateStyleObject);
  StyleMap style_map;
  auto* tasm = GET_TASM_POINTER();

  ForEachLepusValue(*arg0, [&style_map, tasm](const lepus::Value& key,
                                              const lepus::Value& value) {
    ParseSimpleStyleValueToMap(key, value, style_map, tasm);
  });

  const fml::RefPtr<lepus::RefCounted> style_property_map_ref =
      fml::MakeRefCounted<style::DynamicStyleObject>(std::move(style_map));
  return lepus::Value(style_property_map_ref);
}

static void PushStyleObjectToArray(const lepus::Value& value,
                                   style::StyleObject**& arr,
                                   style::StyleObject** global_style_object,
                                   int& idx, int& capacity,
                                   TemplateAssembler* tasm) {
  if (idx >= capacity - 1) {
    int new_cap = capacity <<= 1;
    style::StyleObject** new_array = static_cast<style::StyleObject**>(
        realloc(arr, capacity * sizeof(style::StyleObject*)));
    if (new_array == nullptr) {
      return;
    }
    arr = new_array;
    capacity = new_cap;
  }

  if (value.IsRefCounted() &&
      value.RefCounted()->GetRefType() == lepus::RefType::kStyleObject) {
    auto* p = value.RefCounted().get();
    p->AddRef();
    arr[idx++] = static_cast<style::StyleObject*>(p);
  } else if (value.IsNumber()) {
    auto* p = global_style_object[static_cast<size_t>(value.Number())];
    p->AddRef();
    arr[idx++] = p;
  } else if (value.IsArrayOrJSArray()) {
    ForEachLepusValue(value,
                      [&arr, &global_style_object, &idx, &capacity, tasm](
                          const lepus::Value&, const lepus::Value& value) {
                        PushStyleObjectToArray(value, arr, global_style_object,
                                               idx, capacity, tasm);
                      });
  } else if (value.IsObject()) {
    StyleMap style_map;
    ForEachLepusValue(value, [&style_map, tasm](const lepus::Value& key,
                                                const lepus::Value& value) {
      ParseSimpleStyleValueToMap(key, value, style_map, tasm);
    });
    auto* style_object = new style::StyleObject(std::move(style_map));
    style_object->AddRef();
    arr[idx++] = style_object;
  }
}

RENDERER_FUNCTION_CC(SetStyleObject) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "SimpleStyling::SetStyleObject");
  CHECK_ARGC_GE(SetStyleObject, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, RefCounted, SetStyleObject);
  const auto* arg1 = argv + 1;
  std::unique_ptr<style::StyleObject*, style::StyleObjectArrayDeleter>
      style_object_list = nullptr;

  auto* tasm = GET_TASM_POINTER();
  if (arg1->IsArrayOrJSArray()) {
    int capacity = 6;
    style_object_list = style::CreateStyleObjectArray(capacity);
    auto* style_object_raw_array = style_object_list.get();

    style::StyleObject** global_style_objects =
        tasm->StyleObjectList(DEFAULT_ENTRY_NAME).get();
    int idx = 0;

    PushStyleObjectToArray(*arg1, style_object_raw_array, global_style_objects,
                           idx, capacity, tasm);

    // Reset the raw array here, because the array may be reallocated
    // in PushStyleObjectToArray.
    style_object_list.release();
    style_object_list.reset(style_object_raw_array);
    (style_object_list.get())[idx] = nullptr;
  } else if (arg1->IsString()) {
    style_object_list =
        CreateStyleObjectListFromIdsString(arg1->StringView(), tasm);
  }

  if (const auto element_ref = arg0->RefCounted();
      element_ref->GetRefType() == lepus::RefType::kElement) {
    auto* element_ptr = static_cast<Element*>(element_ref.get());

    element_ptr->SetStyleObjects(std::move(style_object_list));
    TRACE_EVENT(LYNX_TRACE_CATEGORY, "Devtool::ON_NODE_MODIFIED");
    EXEC_EXPR_FOR_INSPECTOR(GET_TASM_POINTER()
                                ->page_proxy()
                                ->element_manager()
                                ->OnElementNodeSetForInspector(element_ptr););
  }

  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetDynamicStyleObject) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "SimpleStyling::SetDynamicStyleObject");
  CHECK_ARGC_GE(SetDynamicStyleObject, 2);
  CONVERT_ARG_AND_CHECK(arg0, 0, RefCounted, SetDynamicStyleObject);
  const auto* arg1 = argv + 1;

  const auto element_ref = arg0->RefCounted();
  if (!element_ref || element_ref->GetRefType() != lepus::RefType::kElement) {
    RETURN_UNDEFINED();
  }
  if (!(arg1->IsString() || arg1->IsObject() ||
        (arg1->IsRefCounted() &&
         arg1->RefCounted()->GetRefType() == lepus::RefType::kStyleObject))) {
    RETURN_UNDEFINED();
  }
  auto* element_ptr = static_cast<Element*>(element_ref.get());
  auto* tasm = GET_TASM_POINTER();
  element_ptr->ReplaceDynamicSimpleStyles(
      CreateDynamicStyleObjectFromValue(*arg1, tasm));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(SetDynamicStyleObjectKV) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "SimpleStyling::SetDynamicStyleObjectKV");
  CHECK_ARGC_GE(SetDynamicStyleObjectKV, 3);
  CONVERT_ARG_AND_CHECK(arg0, 0, RefCounted, SetDynamicStyleObjectKV);
  CONVERT_ARG_AND_CHECK(arg1, 1, Number, SetDynamicStyleObjectKV);
  const auto* arg2 = argv + 2;

  const auto element_ref = arg0->RefCounted();
  if (!element_ref || element_ref->GetRefType() != lepus::RefType::kElement) {
    RETURN_UNDEFINED();
  }
  auto* element_ptr = static_cast<Element*>(element_ref.get());

  const CSSPropertyID css_id = static_cast<CSSPropertyID>(arg1->Int32());
  if (css_id <= kPropertyStart || css_id >= kPropertyEnd) {
    RETURN_UNDEFINED();
  }
  if (arg2->IsNil()) {
    // Dynamic KV nil keeps a reset tombstone in the dynamic carrier instead of
    // deleting the entry. This path intentionally does not reuse
    // UnitHandler::Process(...): UnitHandler only expands shorthand when it is
    // parsing a concrete input value, while nil here means "emit dynamic reset
    // tombstones". Shorthand ids must therefore be expanded eagerly so the
    // carrier stays in canonical longhand form.
    size_t count = 0;
    if (const auto* property_ids =
            CSSProperty::GetExpandedLonghands(css_id, &count);
        property_ids != nullptr) {
      StyleMap reset_styles;
      reset_styles.reserve(count);
      for (size_t index = 0; index < count; ++index) {
        reset_styles.insert_or_assign(property_ids[index], CSSValue());
      }
      element_ptr->AddDynamicSimpleStyles(std::move(reset_styles));
    } else {
      element_ptr->AddDynamicSimpleStyleKV(css_id, CSSValue());
    }
    RETURN_UNDEFINED();
  }

  auto* tasm = GET_TASM_POINTER();
  const auto& configs = tasm->GetPageConfig()->GetCSSParserConfigs();

  StyleMap parsed_styles;
  if (!ParseSimpleStyleValue(css_id, arg2->ToLepusValue(), configs,
                             &parsed_styles)) {
    RETURN_UNDEFINED();
  }
  size_t count = 0;
  if (const auto* property_ids =
          CSSProperty::GetExpandedLonghands(css_id, &count);
      property_ids == nullptr) {
    auto it = parsed_styles.find(css_id);
    // Longhand fast path: avoid rebuilding/merging a full map when parsing
    // produced exactly one canonical property.
    if (parsed_styles.size() == 1 && it != parsed_styles.end()) {
      element_ptr->AddDynamicSimpleStyleKV(css_id, std::move(it->second));
      RETURN_UNDEFINED();
    }
  }
  element_ptr->AddDynamicSimpleStyles(std::move(parsed_styles));
  RETURN_UNDEFINED();
}

RENDERER_FUNCTION_CC(UpdateStyleObject) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "SimpleStyling::UpdateStyleObject");
  CHECK_ARGC_GE(UpdateStyleObject, 2);
  lepus::Value* arg0 = argv;
  CONVERT_ARG_AND_CHECK(arg1, 1, Object, UpdateStyleObject);

  StyleMap style_map;
  auto* tasm = GET_TASM_POINTER();
  ForEachLepusValue(*arg1, [&style_map, tasm](const lepus::Value& key,
                                              const lepus::Value& value) {
    ParseSimpleStyleValueToMap(key, value, style_map, tasm);
  });
  if (const auto style_object_ref = arg0->RefCounted();
      style_object_ref->GetRefType() == lepus::RefType::kStyleObject) {
    auto* style_object_ptr =
        static_cast<style::DynamicStyleObject*>(style_object_ref.get());
    style_object_ptr->UpdateStyleMap(style_map);
  }

  RETURN_UNDEFINED();
}

}  // namespace tasm
}  // namespace lynx
