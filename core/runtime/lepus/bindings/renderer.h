// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_LEPUS_BINDINGS_RENDERER_H_
#define CORE_RUNTIME_LEPUS_BINDINGS_RENDERER_H_

#include <string>

#include "core/runtime/common/bindings/event/context_proxy.h"
#include "core/runtime/element_api/fiber_bindings.h"
#include "core/template_bundle/template_codec/compile_options.h"

namespace lynx {
namespace runtime {
class MTSContext;
class MTSRuntime;
struct RenderBindingFunction;
}  // namespace runtime

namespace lepus {
class Value;
}  // namespace lepus

namespace tasm {

// Pointer of TempateAssembler
constexpr char kTemplateAssembler[] = "$kTemplateAssembler";

constexpr static const char* kCFuncAttachPage = "_AttachPage";
constexpr static const char* kCFuncAppendChild = "_AppendChild";
constexpr static const char* kCFuncAppendSubTree = "_AppendSubTree";
constexpr static const char* kCFuncCloneSubTree = "_CloneSubTree";
constexpr static const char* kCFuncCreateVirtualNode = "_CreateVirtualNode";
constexpr static const char* kCFuncCreateVirtualComponent =
    "_CreateVirtualComponent";
constexpr static const char* kCFuncCreatePage = "_CreatePage";
constexpr static const char* kCFuncSetAttributeTo = "_SetAttributeTo";
constexpr static const char* kCFuncSetStaticAttributeTo =
    "_SetStaticAttributeTo";
constexpr static const char* kCFuncSetStyleTo = "_SetStyleTo";
constexpr static const char* kCFuncSetStaticStyleTo = "_SetStaticStyleTo";
constexpr static const char* kCFuncSetDynamicStyleTo = "_SetDynamicStyleTo";
constexpr static const char* kCFuncSetClassTo = "_SetClassTo";
constexpr static const char* kCFuncSetStaticClassTo = "_SetStaticClassTo";
constexpr static const char* kCFuncSetStaticEventTo = "_SetStaticEventTo";
constexpr static const char* kCFuncSetDataSetTo = "_SetDataSetTo";
constexpr static const char* kCFuncSetEventTo = "_SetEventTo";
constexpr static const char* kCFuncSetId = "_SetId";
constexpr static const char* kCFuncSetStaticStyleTo2 = "_SetStaticStyleTo2";
constexpr static const char* kCFuncSetStaticStyleToByFiber =
    "_SetStaticStyleToByFiber";
constexpr static const char* kCFuncGetGlobalProps = "_GetGlobalProps";
constexpr static const char* kCFuncHandleExceptionInLepus =
    "_HandleExceptionInLepus";
constexpr static const char* kCFuncMarkPageElement = "_MarkPageElement";
constexpr static const char* kCFuncGetSystemInfo = "_GetSystemInfo";

// Set Element Worklet
constexpr static const char* kCFuncSetScriptEventTo = "_SetScriptEventTo";

// Set Gesture Worklet
constexpr static const char* kCFuncCreateGestureDetector =
    "_CreateGestureDetector";

constexpr static const char* kCFuncCreateVirtualSlot = "_CreateVirtualSlot";
constexpr static const char* kCFuncCreateVirtualPlug = "_CreateVirtualPlug";
constexpr static const char* kCFuncCreateVirtualPlugWithComponent =
    "_CreateVirtualPlugWithComponent";
constexpr static const char* kCFuncMarkComponentHasRenderer =
    "_MarkComponentHasRenderer";

// Relevant to component
constexpr static const char* kCFuncSetProp = "_SetProp";
constexpr static const char* kCFuncSetData = "_SetData";
constexpr static const char* kCFuncProcessComponentData = "_ProcessData";
constexpr static const char* kCFuncAddPlugToComponent = "_AddPlugToComponent";
constexpr static const char* kCFuncAppendVirtualPlugToComponent =
    "_AppendPlugToComponent";
constexpr static const char* kCFuncGetComponentData = "_GetComponentData";
constexpr static const char* kCFuncGetComponentProps = "_GetComponentProps";
constexpr static const char* kCFuncUpdateComponentInfo = "_UpdateComponentInfo";
constexpr static const char* kCFuncGetComponentInfo = "_GetComponentInfo";
constexpr static const char* kCFuncCreateVirtualListNode =
    "_CreateVirtualListNode";
constexpr static const char* kCFuncAppendListComponentInfo =
    "_AppendListComponentInfo";
constexpr static const char* kCFuncSetListRefreshComponentInfo =
    "_SetListRefreshComponentInfo";
constexpr static const char* kCFuncCreateVirtualComponentByName =
    "_CreateVirtualComponentByName";
constexpr static const char* kCFuncCreateDynamicVirtualComponent =
    "_CreateDynamicVirtualComponent";
constexpr static const char* kCFuncRenderDynamicComponent =
    "_RenderDynamicComponent";
constexpr static const char* kCFuncAddFallbackToDynamicComponent =
    "_AddFallbackToDynamicComponent";
constexpr static const char* kCFuncSetComponent = "_SetComponent";

constexpr static const char* kCFuncGetLazyLoadCount = "_GetLazyLoadCount";
constexpr static const char* kCFuncThemedTranslation = "_sysTheme";
constexpr static const char* kCFuncThemedLangTranslation = "_sysLang";

// Template API
constexpr static const char* kCFuncRegisterDataProcessor =
    "registerDataProcessor";

// Element Worklet
constexpr static const char* kCFuncRegisterElementWorklet =
    "registerElementWorklet";

// i18n
constexpr static const char* kCFuncReFlushPage = "_ReFlushPage";

// Radon Component
constexpr static const char* kCFuncGetComponentContextData = "_context";
constexpr static const char* kCFuncSetContextData = "_SetContextData";

// air strict mode
// Element SetAttribute
constexpr static const char* kCFunctionTriggerLepusBridge =
    "_TriggerLepusBridge";
constexpr static const char* kCFunctionTriggerLepusBridgeSync =
    "_TriggerLepusBridgeSync";
constexpr static const char* kCFunctionTriggerComponentEvent =
    "_TriggerComponentEvent";

class Utils {
 public:
  static lepus::Value CreateLynx(runtime::MTSRuntime* mts_runtime,
                                 const std::string& version);
  static lepus::Value CreateLynxPerformance(runtime::MTSRuntime* mts_runtime);
  static lepus::Value CreateResponseHandler(runtime::MTSRuntime* mts_runtime,
                                            const lepus::Value& handler_impl);
  static lepus::Value CreateContextProxy(runtime::MTSRuntime* mts_runtime,
                                         runtime::ContextProxy::Type type,
                                         const lepus::Value& proxy_impl);
  static lepus::Value CreateGestureManager(runtime::MTSRuntime* mts_runtime);
  static lepus::Value CreateLepusModule(runtime::MTSRuntime* mts_runtime,
                                        const lepus::Value& module_impl);
};

class Renderer {
 public:
  static void RegisterBuiltin(runtime::MTSRuntime* mts_runtime,
                              ArchOption option,
                              bool enable_element_api_new_registration = false);

 private:
  static lepus::Value SlotFunction(runtime::MTSContext* context,
                                   lepus::Value* args, int size);
  static const runtime::RenderBindingFunction* GetBuiltinFunctionsForRadon(
      int32_t& size);
  static const runtime::RenderBindingFunction* GetBuiltinFunctionsForFiber(
      int32_t& size);
};
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RUNTIME_LEPUS_BINDINGS_RENDERER_H_
