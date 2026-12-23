// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/runtime/lepusng/quick_context.h"

#include <assert.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "base/include/string/string_number_convert.h"
#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "base/include/value/path_parser.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_event.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/renderer/utils/value_utils.h"
#include "core/runtime/common/js_error_reporter.h"
#include "core/runtime/js/jsi/quickjs/quickjs_helper.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/exception.h"
#include "core/runtime/lepus/js_object.h"
#include "core/runtime/lepus/lepus_error_helper.h"
#include "core/runtime/lepusng/jsvalue_helper.h"
#include "core/runtime/lepusng/lynx_api_context_lepusng.h"
#include "core/runtime/lepusng/qjs_callback.h"
#include "core/runtime/profile/runtime_profiler_manager.h"
#include "core/runtime/trace/runtime_trace_event_def.h"
#include "quickjs/include/quickjs.h"

namespace lynx {
namespace lepus {

namespace {

static void PrintByALog(char* msg) { LOGE(msg); }

static LEPUSValue LepusConvertToObjectCallBack(LEPUSContext* ctx,
                                               LEPUSValue val);

// register for quickjs to free LepusRef
static LEPUSValue LepusRefFreeCallBack(LEPUSRuntime*, LEPUSValue val) {
  LEPUSLepusRef* pref = static_cast<LEPUSLepusRef*>(LEPUS_VALUE_GET_PTR(val));
  void* payload = pref->p;
  pref->p = nullptr;
  if (payload != nullptr) {
    reinterpret_cast<fml::RefCountedThreadSafeStorage*>(payload)->Release();
  }
  return LEPUS_UNDEFINED;
}

static void RefCountedObjVisitor(LEPUSRuntime* rt, void* p, uint64_t trace_tool,
                                 int tag, LEPUS_MarkFunc* mark_func) {
  if (tag != ValueType::Value_RefCounted) return;
  auto* ref_counted = static_cast<lepus::RefCounted*>(p);
  ref_counted->visitor(rt, reinterpret_cast<void*>(mark_func), trace_tool);
}

static LEPUSValue LepusReportSetConstValueError(LEPUSContext* ctx,
                                                const LEPUSValue& obj,
                                                LEPUSValue prop) {
  lepus::QuickContext* qctx = QuickContext::GetFromJsContext(ctx);
  return qctx->ReportSetConstValueError(obj, prop);
}

// callback for quickjs setProperty for LepusRef
static LEPUSValue LepusRefSetPropertyCallBack(LEPUSContext* ctx,
                                              LEPUSValue thisObj,
                                              LEPUSValue prop, int idx,
                                              LEPUSValue val) {
  DCHECK(LEPUS_IsLepusRef(thisObj));
  LEPUSLepusRef* pref =
      static_cast<LEPUSLepusRef*>(LEPUS_VALUE_GET_PTR(thisObj));
  auto* ref_ptr = static_cast<lepus::RefCounted*>(pref->p);
  if (ref_ptr->GetRefType() != RefType::kLepusTable &&
      ref_ptr->GetRefType() != RefType::kLepusArray) {
    // only table and array can set property
    return LEPUS_UNDEFINED;
  }
  if (ref_ptr->IsConst()) {
    return LepusReportSetConstValueError(ctx, thisObj, prop);
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY, QUICK_CONTEXT_SET_PROPERTY_CALLBACK);
  Value lepus_val = MK_JS_LEPUS_VALUE(ctx, val);
  bool gc_flag = LEPUS_IsGCMode(ctx);
  switch (pref->tag) {
    case Value_Table: {
      auto* dic = reinterpret_cast<lepus::Dictionary*>(ref_ptr);
      const char* name = LEPUS_ToCString(ctx, prop);
      HandleScope func_scope(ctx, reinterpret_cast<void*>(&name),
                             HANDLE_TYPE_CSTRING);
      dic->SetValue(name, lepus_val);
      if (!gc_flag) LEPUS_FreeCString(ctx, name);
    } break;
    case Value_Array: {
      CArray* array = reinterpret_cast<CArray*>(ref_ptr);
      uint32_t old_size = static_cast<uint32_t>(array->size());
      if (idx >= 0) {
        array->set(idx, lepus_val);
        for (auto i = old_size; i < static_cast<uint32_t>(idx); ++i) {
          const_cast<lepus::Value&>(array->get(i)).SetUndefined();
        }
      } else {
        LEPUSAtom prop_atom = LEPUS_ValueToAtom(ctx, prop);
        LEPUSAtom len_atom =
            QuickContext::GetFromJsContext(ctx)->GetLengthAtom();
        if (prop_atom == len_atom) {
          uint32_t new_array_len = 0;
          if (LEPUS_ToUint32(ctx, &new_array_len, val) == 0) {
            array->resize(new_array_len);
            for (auto i = old_size; i < new_array_len; ++i) {
              const_cast<lepus::Value&>(array->get(i)).SetUndefined();
            }
          }
        }
        if (!gc_flag) LEPUS_FreeAtom(ctx, prop_atom);
      }
    } break;
  }
  return LEPUS_UNDEFINED;
}

static void LepusRefFreeStringCache(void* old_p, void* p) {
  if (old_p) {
    base::RefCountedStringImpl* impl =
        reinterpret_cast<base::RefCountedStringImpl*>(old_p);
    impl->Release();
  }

  if (p) {
    base::RefCountedStringImpl* impl =
        reinterpret_cast<base::RefCountedStringImpl*>(p);
    impl->AddRef();
  }
}

static LEPUSValue LepusRefGetPropertyCallBack(LEPUSContext* ctx,
                                              LEPUSValue thisObj,
                                              LEPUSAtom prop, int idx) {
  DCHECK(LEPUS_IsLepusRef(thisObj));
  TRACE_EVENT(LYNX_TRACE_CATEGORY, QUICK_CONTEXT_GET_PROPERTY_CALLBACK);
  LEPUSLepusRef* pref =
      static_cast<LEPUSLepusRef*>(LEPUS_VALUE_GET_PTR(thisObj));
  switch (pref->tag) {
    case Value_Table: {
      const char* name = LEPUS_AtomToCString(ctx, prop);
      HandleScope func_scope(ctx, reinterpret_cast<void*>(&name),
                             HANDLE_TYPE_CSTRING);
      auto* dic = LEPUSValueHelper::GetLepusTable(thisObj);
      auto it = dic->find(name);
      if (!LEPUS_IsGCMode(ctx)) LEPUS_FreeCString(ctx, name);
      if (it != dic->end()) {
        return LEPUSValueHelper::ToJsValue(ctx, it->second);
      }
    } break;
    case Value_Array: {
      auto* carray = LEPUSValueHelper::GetLepusArray(thisObj);
      if (idx >= 0) {
        if (static_cast<size_t>(idx) < carray->size()) {
          return LEPUSValueHelper::ToJsValue(ctx, carray->get(idx));
        }
        return LEPUS_UNDEFINED;
      } else if (LEPUSAtomIsLengthProp(ctx, prop)) {
        return LEPUS_NewInt32(ctx, static_cast<int32_t>(carray->size()));
      }
    } break;
    case Value_JSObject:
    case Value_ByteArray:
    case Value_RefCounted: {
      return LEPUS_UNDEFINED;
    }
    default:
      assert(false);
      break;
  }

  return LEPUS_UNINITIALIZED;
}

static size_t LepusRefGetLengthCallBack(LEPUSContext* ctx, LEPUSValue val) {
  if (!LEPUS_IsLepusRef(val)) return 0;
  LEPUSLepusRef* pref = static_cast<LEPUSLepusRef*>(LEPUS_VALUE_GET_PTR(val));
  if (!LEPUS_IsUndefined(pref->lepus_val))
    return LEPUS_GetLength(ctx, pref->lepus_val);
  switch (pref->tag) {
    case Value_Table:
      return reinterpret_cast<Dictionary*>(pref->p)->size();
    case Value_Array:
      return reinterpret_cast<CArray*>(pref->p)->size();
    case Value_RefCounted:
      return 0;
    default:
      assert(false);
      break;
  }
  return 0;
}

static size_t LepusRefDeepEqualCallBack(LEPUSValue val1, LEPUSValue val2) {
  if (!LEPUS_IsLepusRef(val1) || !LEPUS_IsLepusRef(val2)) return 0;
  if (LEPUS_GetLepusRefTag(val1) != LEPUS_GetLepusRefTag(val2)) return 0;
  int tag = LEPUS_GetLepusRefTag(val1);
  void* pv1 = LEPUS_GetLepusRefPoint(val1);
  void* pv2 = LEPUS_GetLepusRefPoint(val2);
  switch (tag) {
    case Value_Table:
      return *static_cast<Dictionary*>(pv1) == *static_cast<Dictionary*>(pv2);
    case Value_Array:
      return *static_cast<CArray*>(pv1) == *static_cast<CArray*>(pv2);
    case Value_JSObject:
      return *static_cast<LEPUSObject*>(pv1) == *static_cast<LEPUSObject*>(pv2);
    default:
      return 0;
  }
}

static LEPUSValue LepusConvertToObjectCallBack(LEPUSContext* ctx,
                                               LEPUSValue val) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, QUICK_CONTEXT_CONVERT_TO_OBJECT_CALLBACK);
  LEPUSLepusRef* pref = static_cast<LEPUSLepusRef*>(LEPUS_VALUE_GET_PTR(val));
  auto* ref_base_ptr = static_cast<lepus::RefCountedBase*>(pref->p);
  LEPUSValue result;
  switch (pref->tag) {
    case Value_Table: {
      result = LEPUSValueHelper::TableToJsValue(
          ctx, *static_cast<const Dictionary*>(ref_base_ptr), false);
    } break;
    case Value_Array: {
      result = LEPUSValueHelper::ArrayToJsValue(
          ctx, *static_cast<const CArray*>(ref_base_ptr), false);
    } break;
    case Value_RefCounted: {
      auto* ref_ptr = static_cast<lepus::RefCounted*>(ref_base_ptr);
      if (ref_ptr->js_object_cache) {
        return LEPUSValueHelper::ToJsValue(ctx, *(ref_ptr->js_object_cache));
      }
      result = LEPUSValueHelper::RefCountedToJSValue(ctx, *ref_ptr);
      // Keep an extra reference in `js_object_cache` to avoid double-free.
      // `result` is returned to QuickJS as-is; cache must own its own ref.
      LEPUSValue cached = LEPUS_DupValue(ctx, result);
      ref_ptr->js_object_cache =
          LepusValueFactory(ctx).CreatePtr(std::move(cached));
    } break;
    default:
      return LEPUS_UNDEFINED;
  }
  return result;
}

static LEPUSValue LepusrefToString(LEPUSContext* ctx, LEPUSValue val) {
  if (!LEPUS_IsLepusRef(val)) return LEPUS_UNDEFINED;
  LEPUSLepusRef* pref = static_cast<LEPUSLepusRef*>(LEPUS_VALUE_GET_PTR(val));
  Value lepus_val;
  std::ostringstream s;
  switch (pref->tag) {
    case Value_Table: {
      return LEPUS_NewString(ctx, "[object Object]");
    }

    case Value_Array: {
      lepus_val.SetArray(
          fml::RefPtr<lepus::CArray>(reinterpret_cast<CArray*>(pref->p)));
      s << lepus_val;
      return LEPUS_NewString(ctx, s.str().c_str());
    }

    case Value_JSObject: {
      return LEPUS_NewString(ctx, "[object JSObject]");
    }

    case Value_ByteArray: {
      return LEPUS_NewString(ctx, "[object ByteArray]");
    }

    default: {
      return LEPUS_NewString(ctx, "");
    }
  }

  return LEPUS_UNDEFINED;
}

}  // namespace

#define PRIM_CFUNCTION(name)                                          \
  static LEPUSValue name(LEPUSContext* ctx, LEPUSValueConst this_val, \
                         int argc, LEPUSValueConst* argv)

static std::string GetPrintStr(LEPUSContext* ctx, int32_t argc,
                               LEPUSValueConst* argv) {
  std::ostringstream ss;
  for (int32_t i = 0; i < argc; i++) {
    MK_JS_LEPUS_VALUE(ctx, argv[i]).PrintValue(ss);
    if (i < argc - 1) {
      ss << " ";
    }
  }
  return ss.str();
}

PRIM_CFUNCTION(Console_Log) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("log", "[main-thread.js] " + result);

#if defined(LEPUS_PC)
  LOGI("[main-thread.js] " + result);
#endif
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Profile) {
  if (argc == 0) {
    return LEPUS_UNDEFINED;
  }
  std::ostringstream ss;
  ss << "Lepus::";
  MK_JS_LEPUS_VALUE(ctx, argv[0]).PrintValue(ss);

  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY, nullptr,
                    [&](lynx::perfetto::EventContext ctx) {
                      ctx.event()->set_name(ss.str());
                    });

  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_ProfileEnd) {
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY);

  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_ALog) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("alog", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Report) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("report", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Error) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("error", "[main-thread.js] " + result);
  const std::string result_msg = "console.error: \n\n" + result;
  lctx->ReportErrorWithMsg(result_msg, error::E_MTS_RUNTIME_ERROR);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Warn) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("warn", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Debug) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("debug", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Info) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("info", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Count) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("count", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_CountReset) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("countReset", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Group) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("group", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_GroupCollapsed) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("groupCollapsed", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_GroupEnd) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("groupEnd", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Time) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("time", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_TimeLog) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("timeLog", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_TimeEnd) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("timeEnd", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

PRIM_CFUNCTION(Console_Table) {
  lepus::QuickContext* lctx = lepus::QuickContext::GetFromJsContext(ctx);
  std::string result = GetPrintStr(ctx, argc, argv);
  lctx->OnBTSConsoleEvent("table", "[main-thread.js] " + result);
  return LEPUS_UNDEFINED;
}

void RegisterQuickCFun(QuickContext* ctx, LEPUSValue& obj, const char* name,
                       int argc, LEPUSCFunction* func) {
  LEPUSValue cf = LEPUS_NewCFunction(ctx->context(), func, name, argc);
  auto holder = MK_JS_LEPUS_VALUE(ctx->context(), cf);
  LEPUSValueHelper::SetProperty(ctx->context(), obj, name, cf);
}

void RegisterConsole(QuickContext* ctx) {
  LEPUSValue obj = LEPUS_NewObject(ctx->context());
  auto holder = MK_JS_LEPUS_VALUE(ctx->context(), obj);
  RegisterQuickCFun(ctx, obj, "profile", 1, Console_Profile);
  RegisterQuickCFun(ctx, obj, "profileEnd", 0, Console_ProfileEnd);
  RegisterQuickCFun(ctx, obj, "log", 1, Console_Log);
  RegisterQuickCFun(ctx, obj, "alog", 1, Console_ALog);
  RegisterQuickCFun(ctx, obj, "report", 1, Console_Report);
  RegisterQuickCFun(ctx, obj, "info", 1, Console_Info);
  RegisterQuickCFun(ctx, obj, "warn", 1, Console_Warn);
  RegisterQuickCFun(ctx, obj, "error", 1, Console_Error);
  RegisterQuickCFun(ctx, obj, "debug", 1, Console_Debug);
  RegisterQuickCFun(ctx, obj, "count", 0, Console_Count);
  RegisterQuickCFun(ctx, obj, "countReset", 0, Console_CountReset);
  RegisterQuickCFun(ctx, obj, "group", 0, Console_Group);
  RegisterQuickCFun(ctx, obj, "groupCollapsed", 0, Console_GroupCollapsed);
  RegisterQuickCFun(ctx, obj, "groupEnd", 0, Console_GroupEnd);
  RegisterQuickCFun(ctx, obj, "time", 0, Console_Time);
  RegisterQuickCFun(ctx, obj, "timeLog", 0, Console_TimeLog);
  RegisterQuickCFun(ctx, obj, "timeEnd", 0, Console_TimeEnd);
  RegisterQuickCFun(ctx, obj, "table", 1, Console_Table);
  ctx->RegisterGlobalProperty("console", obj);
}

static void SetFuncsAndRegisterPrimJSCallbacks(LEPUSRuntime* rt) {
  static void* funcs[] = {
      reinterpret_cast<void*>(PrintByALog),
      reinterpret_cast<void*>(LepusHasProperty),
      reinterpret_cast<void*>(LepusDeleteProperty),
      reinterpret_cast<void*>(LEPUSValueGetOwnPropertyNames),
      reinterpret_cast<void*>(LEPUSValueDeepEqualCallBack),
      reinterpret_cast<void*>(LEPUSRefArrayPushCallBack),
      reinterpret_cast<void*>(LEPUSRefArrayPopCallBack),
      reinterpret_cast<void*>(LEPUSRefArrayFindCallBack),
      reinterpret_cast<void*>(LEPUSRefArrayReverse),
      reinterpret_cast<void*>(LEPUSRefArraySlice)};

  static constexpr int32_t kCountFuncs = sizeof(funcs) / sizeof(funcs[0]);
  auto registered_count = 1;  // only PrintByALog
  if (!tasm::LynxEnv::GetInstance().IsDisabledLepusngOptimize()) {
    registered_count = kCountFuncs;
  }
  RegisterPrimJSCallbacks(rt, reinterpret_cast<void**>(funcs),
                          registered_count);
}

QuickContextEnvWrapper::QuickContextEnvWrapper(lepus::QuickContext* qctx,
                                               LEPUSContext* ctx)
    : qctx_(qctx) {
  env_.ctx = reinterpret_cast<lynx_api_context>(
      new lynx_api_context__lepusng(&env_, ctx));
};

void QuickContextEnvWrapper::DetachEnv() {
  if (env_.ctx) {
    delete reinterpret_cast<lynx_api_context__lepusng*>(env_.ctx);
    env_.ctx = nullptr;
  }
  qctx_ = nullptr;
}

LEPUSContext* QuickContextEnvWrapper::GetJsContextFromEnv(lynx_api_env env) {
  if (!env || !env->ctx) {
    return nullptr;
  }
  return reinterpret_cast<lynx_api_context__lepusng*>(env->ctx)->ctx;
}

LEPUSRuntimeData::LEPUSRuntimeData(bool disable_tracing_gc, int runtime_mode) {
  runtime_ = LEPUS_NewRuntimeWithMode(runtime_mode);
  if (disable_tracing_gc || tasm::LynxEnv::GetInstance().IsDisableTracingGC()) {
    LEPUS_SetRuntimeInfo(runtime_, "Lynx_LepusNG_RC");
  } else {
    LEPUS_SetRuntimeInfo(runtime_, "Lynx_LepusNG");
  }

  SetFuncsAndRegisterPrimJSCallbacks(runtime_);
  lepus_context_ = LEPUS_NewContext(runtime_);
  length_atom_ = LEPUS_NewAtom(lepus_context_, "length");
}

LEPUSRuntimeData::~LEPUSRuntimeData() {
  auto* wrapper = QuickContextEnvWrapper::GetFromJsContext(lepus_context_);
  LEPUS_FreeContext(lepus_context_);
  LEPUS_FreeRuntime(runtime_);
  wrapper->DetachEnv();
}

QuickContext::QuickContext(runtime::MTSRuntime* runtime_private,
                           bool disable_tracing_gc, int runtime_mode,
                           const tasm::PageOptions& page_options)
    : LEPUSRuntimeData(disable_tracing_gc, runtime_mode),
      runtime::MTSContext(runtime_private),
      use_lepus_strict_mode_(false),
      debuginfo_outside_(false),
      current_this_(LEPUS_UNDEFINED) {
  // TODO(nihao.royal): maybe add a platform interface to enable the runtime
  // leak checker later;
  if (tasm::LynxEnv::GetInstance().EnableQuickJsThreadChecker()) {
    EnableRuntimeLeakCheck(true);
    BindCurrentThread();
  }
  LEPUSLepusRefCallbacks callbacks = GetLepusRefCall();
  RegisterLepusRefCallbacks(runtime_, &callbacks);
  LEPUS_SetMaxStackSize(context(), static_cast<size_t>(ULLONG_MAX));
  LEPUS_SetContextOpaque(lepus_context_,
                         new QuickContextEnvWrapper(this, lepus_context_));
  Initialize();
  RegisterLepusType(runtime_, Value_Array, Value_Table);
  // data associated with debugger need to be initialized
  gc_flag_ = LEPUS_IsGCModeRT(runtime_);
  LEPUS_SetGCObserver(runtime_, static_cast<GCObserver*>(this));

#if ENABLE_TRACE_PERFETTO
  notification_callback_ = std::make_unique<base::NotificationCallback>(
      base::NotificationCallback::CallbackList{
          {LYNX_ON_TRACE_BEGIN_NOTIFICATION,
           [this](const std::string& tag, intptr_t data) {
             if (this->runtime_) {
               LEPUS_SetGCInfoThreshold(
                   this->runtime_,
                   lynx::runtime::kMemoryReportDeltaThresholdInTrace);
             }
           }},
          {runtime::kMTSReportMemoryInfo,
           [this](const std::string& tag, intptr_t data) {
             if (this->runtime_) {
               this->force_report_memory_info_ = true;
               LEPUS_ReportGCInfo(this->runtime_);
             }
           }},
          {runtime::kMTSTakeVMSnapshot,
           [this](const std::string& tag, intptr_t data) {
             intptr_t* payload = reinterpret_cast<intptr_t*>(data);
             MTSContext* ctx = reinterpret_cast<MTSContext*>(payload[0]);
             if (ctx == static_cast<MTSContext*>(this)) {
               const char* identifier =
                   reinterpret_cast<const char*>(payload[1]);
               if (runtime::js::detail::QuickjsHelper::
                       TakeHeapSnapshotAndWriteToTrace(this->lepus_context_,
                                                       identifier)) {
                 base::NotificationCallback::Notify(
                     runtime::kVMSnapshotCaptured, 0);
               }
             }
           }}});

  if (trace::TraceController::Instance()->IsTracingStarted()) {
    LEPUS_SetGCInfoThreshold(runtime_,
                             lynx::runtime::kMemoryReportDeltaThresholdInTrace);
  }
#endif
}

QuickContext::~QuickContext() {
  if (runtime_) {
    LEPUS_SetGCObserver(runtime_, nullptr);
  }
}

void QuickContext::OnGC(std::string mem_info) {
#if ENABLE_TRACE_PERFETTO
  if (trace::TraceController::Instance()->GetMemoryTraceConfig()) {
    auto usage = runtime::js::detail::QuickjsHelper::GetMemoryUsage(runtime_);
    std::unordered_map<std::string, std::string> info{
        {lynx::runtime::kRawRuntimeHeapSize, std::to_string(usage.heap_size)},
        {lynx::runtime::kRawRuntimeBaseMemoryInfo,
         std::to_string(usage.base_size)},
        {lynx::runtime::kRawRuntimePageRssMemoryInfo,
         std::to_string(usage.page_rss_size)}};
    if (force_report_memory_info_) {
      info[lynx::runtime::kForceReportMemoryInfo] = "1";
      force_report_memory_info_ = false;
    }
    OnContextGC(std::move(info));
    return;
  }
#endif
  OnContextGC({{lynx::runtime::kRawRuntimeHeapSize,
                std::to_string(LEPUS_GetHeapSize(runtime_))}});
}

void QuickContext::Initialize() {
  // If Lepus debug is on, console object will be reset by debugger.
  RegisterConsole(this);
  RegisterLepusVerion();
}

void QuickContext::RegisterLepusVerion() {
  LEPUSContext* ctx = context();
  HandleScope func_scope(ctx);
  LEPUSAtom atom = LEPUS_NewAtom(ctx, "__lepus_version__");
  func_scope.PushLEPUSAtom(atom);
  LEPUSValue global_obj = LEPUS_GetGlobalObject(ctx);
  LEPUSValue str = LEPUS_NewString(ctx, LYNX_LEPUS_VERSION);
  func_scope.PushHandle(&str, HANDLE_TYPE_LEPUS_VALUE);
  LEPUS_DefinePropertyValue(ctx, global_obj, atom, str, LEPUS_PROP_ENUMERABLE);
  if (!LEPUS_IsGCMode(ctx)) {
    LEPUS_FreeAtom(ctx, atom);
    LEPUS_FreeValue(ctx, global_obj);
  }
}

void QuickContext::SetTopLevelFunction(LEPUSValue val) {
  top_level_functions_.clear();
  if (!LEPUS_IsUndefined(val)) {
    top_level_functions_.push_back(
        MK_JS_LEPUS_VALUE(context(), std::move(val)));
  }
}

LEPUSValue QuickContext::GetTopLevelFunction() const {
  return top_level_functions_.empty()
             ? LEPUS_UNDEFINED
             : WRAP_AS_JS_VALUE(top_level_functions_.front().value());
}

void QuickContext::SetEnableStrictCheck(bool val) {
  use_lepus_strict_mode_ = val;
}

void QuickContext::SetFunctionFileName(LEPUSValue func_obj,
                                       const char* file_name) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_SET_FUNC_FILE_NAME,
              [&](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("file_name", file_name);
              });
  if (file_name != nullptr) {
    LEPUS_SetFuncFileName(context(), func_obj, file_name);
  }
}

void QuickContext::SetStackSize(uint32_t stack_size) {
  stack_size_ = stack_size;
  if (stack_size_ > 0) {
    LEPUS_SetVirtualStackSize(context(), stack_size_);
  }
}

bool QuickContext::Execute() {
  return ExecuteBinaryWithBundle(nullptr, nullptr);
}

bool QuickContext::ExecuteBinaryWithBundle(const runtime::ContextBundle*,
                                           Value* ret_val) {
  if (top_level_functions_.empty()) {
    LOGE("no compiled function object");
    return false;
  }
  bool executed = false;
  for (const auto& function : top_level_functions_) {
    auto entry = WRAP_AS_JS_VALUE(function.value());
    if (LEPUS_IsUndefined(entry)) {
      continue;
    }
    // LEPUS_EvalFunction consumes its argument. Keep each entry reusable.
    ExecuteBinaryInternal(ret_val, LEPUS_DupValue(context(), entry));
    executed = true;
  }
  return executed;
}

void QuickContext::ExecuteBinaryInternal(Value* ret_val, LEPUSValue function) {
  if (!use_lepus_strict_mode_) {
    LEPUS_SetNoStrictMode(context());
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_EXECUTE);
  LEPUSValue global = LEPUS_GetGlobalObject(context());
  LEPUSValue ret = LEPUS_EvalFunction(context(), function, global);
  if (LEPUS_IsException(ret)) {
    constexpr const static char* kErrorPrefix =
        "QuickContext::Execute() exception!!!\n";
    int32_t err_code;
    const std::string log = GetExceptionMessage(kErrorPrefix, &err_code);
    LOGE("Run error:\n" << log);
    ReportErrorWithMsg(log, err_code);
  }
  HandleScope func_scope(context(), &ret, HANDLE_TYPE_LEPUS_VALUE);
  EvalLepusPendingTask();

  if (!gc_flag_) LEPUS_FreeValue(context(), global);
  if (ret_val) {
    *ret_val = MK_JS_LEPUS_VALUE(lepus_context_, ret);
  }
  if (!gc_flag_) {
    LEPUS_FreeValue(context(), ret);
  }
}

std::string QuickContext::GetDebugDescription() const {
  return runtime::js::detail::QuickjsHelper::GetDebugDescription(runtime_);
}

void QuickContext::TriggerVmGC() {
  if (!gc_flag_) return;
  LEPUS_TrigGC(runtime_);
}

void QuickContext::UpdateGCTiming(bool is_start) {
  if (!gc_flag_) return;
  if (is_start) {
    gc_info_start_ = LEPUS_GetGCTimingInfo(context(), is_start);
  } else {
    char* gc_info_end_ = LEPUS_GetGCTimingInfo(context(), is_start);
    ReportGCTimingEvent(gc_info_start_, gc_info_end_);
  }
}

std::unique_ptr<base::Buffer> QuickContext::TakeHeapSnapshot(
    const char*& error) {
  return runtime::js::detail::QuickjsHelper::TakeHeapSnapshot(lepus_context_,
                                                              error);
}

int64_t QuickContext::GetCurrentHeapSizeBytes() {
  // Read current heap stats only. Active memory queries must not trigger GC
  // because doing so would change the memory state being observed.
  return runtime_ ? static_cast<int64_t>(LEPUS_GetHeapSize(runtime_)) : 0;
}

class GCPauseSuppressionMode {
 public:
  explicit GCPauseSuppressionMode(LEPUSRuntime* rt) : runtime_(rt) {
    origin_mode_ = LEPUS_GetGCPauseSuppressionMode(rt);
    LEPUS_SetGCPauseSuppressionMode(rt, true);
  }
  ~GCPauseSuppressionMode() {
    LEPUS_SetGCPauseSuppressionMode(runtime_, origin_mode_);
  }

 private:
  LEPUSRuntime* runtime_;
  bool origin_mode_;
};

Value QuickContext::CallArgs(const base::String& name, const Value* args[],
                             size_t args_count, bool pause_suppression_mode) {
  if (pause_suppression_mode) {
    GCPauseSuppressionMode mode(LEPUS_GetRuntime(lepus_context_));
    return CallArgs(name, args, args_count, false);
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_CALL,
              [&](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("name", name.str());
              });
  LEPUSValue quick_args[args_count];
  HandleScope func_scope(lepus_context_);
  func_scope.PushLEPUSValueArrayHandle(quick_args,
                                       static_cast<int>(args_count));
  for (size_t i = 0; i < args_count; ++i) {
    quick_args[i] = LEPUSValueHelper::ToJsValue(lepus_context_, *(args[i]));
  }
  Value ret = MK_JS_LEPUS_VALUE(lepus_context_,
                                GetAndCall(name.str(), quick_args, args_count));
  if (!gc_flag_) {
    for (auto it : quick_args) {
      LEPUS_FreeValue(lepus_context_, it);
    }
  }
  return ret;
}

Value QuickContext::CallClosureArgs(const Value& closure, const Value* args[],
                                    size_t args_count) {
  LEPUSValue lepus_closure =
      LEPUSValueHelper::ToJsValue(lepus_context_, closure);
  HandleScope func_scope(lepus_context_, &lepus_closure,
                         HANDLE_TYPE_LEPUS_VALUE);
  DCHECK(LEPUSValueHelper::IsJsFunction(lepus_context_, lepus_closure));
  LEPUSValue quick_args[args_count];
  func_scope.PushLEPUSValueArrayHandle(quick_args,
                                       static_cast<int>(args_count));
  for (size_t i = 0; i < args_count; ++i) {
    quick_args[i] = LEPUSValueHelper::ToJsValue(lepus_context_, *(args[i]));
  }
  Value ret = MK_JS_LEPUS_VALUE(
      lepus_context_, InternalCall(lepus_closure, quick_args, args_count));
  if (!LEPUS_IsGCModeRT(runtime_)) {
    for (auto it : quick_args) {
      LEPUS_FreeValue(context(), it);
    }
    LEPUS_FreeValue(lepus_context_, lepus_closure);
  }
  return ret;
}

bool QuickContext::CheckTableShadowUpdatedWithTopLevelVariable(
    const lepus::Value& update) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, QUICK_CONTEXT_CHECK_TABLE_SHADOW_UPDATED);
  bool enable_deep_check = false;
#if ENABLE_INSPECTOR && (ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE)
  if (lynx::tasm::LynxEnv::GetInstance().IsTableDeepCheckEnabled()) {
    enable_deep_check = true;
  }
#endif
  auto update_type = update.Type();
  if (update_type != ValueType::Value_Table) {
    return true;
  }
  // page new data from setData
  auto update_table_value = update.Table();
  // shadow compare new_data_table && top level
  // if any top level data are different, need update;
  for (auto& update_data_iterator : *update_table_value) {
    const auto& key = update_data_iterator.first.str();
    auto val = update_data_iterator.second;
    auto result = ParseValuePath(key);
    if (result.empty()) {
      return true;
    }
    auto front_value = result.begin();
    LEPUSAtom atom = LEPUS_NewAtom(context(), front_value->c_str());
    Value value = MK_JS_LEPUS_VALUE(lepus_context_,
                                    LEPUS_GetGlobalVar(context(), atom, false));
    if (!gc_flag_) LEPUS_FreeAtom(context(), atom);
    result.erase(front_value);
    for (auto& it : result) {
      if (value.IsTable()) {
        base::String key(it);
        if (!value.Table()->Contains(key)) {
          // target table did not have this new key
          return true;
        }
        value = (value.Table()->GetValue(key));
      } else if (value.IsArray()) {
        int index;
        if (lynx::base::StringToInt(it, &index, 10)) {
          if (static_cast<size_t>(index) >= value.Array()->size()) {
            // the array's size is smaller.
            return true;
          }
          value = value.Array()->get(index);
        }
      }
    }

    if (value.IsUndefined() || value.IsJSUndefined() || value.IsNil()) {
      return true;
    }
    if (!enable_deep_check &&
        tasm::CheckTableValueNotEqual(value.ToLepusValue(), val)) {
      return true;
    }
#if ENABLE_INSPECTOR && (ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE)
    if (enable_deep_check &&
        tasm::CheckTableDeepUpdated(value.ToLepusValue(), val, false)) {
      return true;
    }
#endif
  }
  return false;
}

bool QuickContext::UpdateTopLevelVariableByPath(base::Vector<std::string>& path,
                                                const lepus::Value& val) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, QUICK_CONTEXT_UPDATE_TOP_LEVEL_VARIABLE);
  if (!path.empty()) {
    // for performance.
    if (path.size() == 1) {
      HandleScope block_scope(context());
      LEPUSAtom atom = LEPUS_NewAtom(context(), path.begin()->c_str());
      block_scope.PushLEPUSAtom(atom);
      LEPUSValue lepus_val = LEPUSValueHelper::ToJsValue(lepus_context_, val);
      block_scope.PushHandle(&lepus_val, HANDLE_TYPE_LEPUS_VALUE);
      int ret = LEPUS_SetGlobalVar(context(), atom, lepus_val, 2);
      if (!gc_flag_) LEPUS_FreeAtom(context(), atom);
      return ret >= 0;
    }
    HandleScope block_scope(context());
    auto front_value = path.begin();
    LEPUSAtom atom = LEPUS_NewAtom(context(), front_value->c_str());
    block_scope.PushLEPUSAtom(atom);
    Value value = MK_JS_LEPUS_VALUE(lepus_context_,
                                    LEPUS_GetGlobalVar(context(), atom, false));
    if (value.IsUndefined() || value.IsJSUndefined() || value.IsNil()) {
      if (!gc_flag_) LEPUS_FreeAtom(context(), atom);
      return false;
    }
    path.erase(front_value);
    lepus::Value::UpdateValueByPath(value, val, path);
    LEPUSValue lepus_val_new =
        LEPUSValueHelper::ToJsValue(lepus_context_, value);
    block_scope.PushHandle(&lepus_val_new, HANDLE_TYPE_LEPUS_VALUE);
    int ret = LEPUS_SetGlobalVar(context(), atom, lepus_val_new, 2);
    if (!gc_flag_) LEPUS_FreeAtom(context(), atom);
    return ret >= 0;
  }
  return false;
}

void QuickContext::ResetTopLevelVariable() {
  // TODO(nihao) lepus NG support reset top var.
}

void QuickContext::ResetTopLevelVariableByVal(const Value& val) {
  // TODO(nihao) lepus NG support reset top var.
}

lepus::Value QuickContext::GetTopLevelVariable(bool ignore_callable) {
  // assert(false);
  LOGE("GetTopLevelVariable.... \n");
  return lepus::Value();
}

LEPUSValue QuickContext::GetProperty(const std::string& name,
                                     LEPUSValue this_obj) {
  LEPUSAtom atom = LEPUS_NewAtom(context(), name.c_str());
  LEPUSValue ret = LEPUS_GetProperty(context(), this_obj, atom);
  if (!gc_flag_) LEPUS_FreeAtom(context(), atom);
  if (LEPUS_IsException(ret)) return LEPUS_UNDEFINED;
  return ret;
}

bool QuickContext::GetTopLevelVariableByName(const base::String& name,
                                             lepus::Value* ret) {
  HandleScope func_scope(context());
  LEPUSAtom atom = LEPUS_NewAtom(context(), name.c_str());
  func_scope.PushLEPUSAtom(atom);
  Value variable =
      MK_JS_LEPUS_VALUE(context(), LEPUS_GetGlobalVar(context(), atom, false));
  if (!gc_flag_) LEPUS_FreeAtom(context(), atom);
  if (variable.IsEmpty()) {
    return false;
  }
  *ret = variable;
  return true;
}

void QuickContext::SetGlobalData(const base::String& name, Value value) {
  LEPUSValue v = LEPUSValueHelper::ToJsValue(context(), value);
  if (gc_flag_) {
    HandleScope block_scope(context(), &v, HANDLE_TYPE_LEPUS_VALUE);
    RegisterGlobalProperty(name.c_str(), v);
  } else {
    RegisterGlobalProperty(name.c_str(), v);
  }
}

void QuickContext::ResetGlobalData(const base::String& name, Value value) {
  SetGlobalData(name, std::move(value));
}

lepus::Value QuickContext::GetGlobalData(const base::String& name) {
  return MK_JS_LEPUS_VALUE(context(), SearchGlobalData(name.str()));
}

void QuickContext::SetGCThreshold(int64_t threshold) {
  LEPUS_SetGCThreshold(runtime_, threshold);
}

LEPUSValue QuickContext::GetAndCall(const std::string& name, LEPUSValue* args,
                                    size_t size) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_GET_AND_CALL, "name",
              name);
  LEPUSContext* ctx = context();
  HandleScope func_scope(ctx);
  LEPUSValue ret;
  LEPUSAtom name_atom = LEPUS_NewAtom(context(), name.c_str());
  func_scope.PushLEPUSAtom(name_atom);
  LEPUSValue caller = LEPUS_GetGlobalVar(context(), name_atom, 0);
  if (!LEPUS_IsFunction(lepus_context_, caller)) {
    LEPUS_ThrowTypeError(lepus_context_, "%s is not a function", name.c_str());
    ReportErrorWithMsg(GetExceptionMessage(), error::E_MTS_RUNTIME_ERROR);
    ret = LEPUS_EXCEPTION;
  } else {
    ret = InternalCall(caller, args, size);
  }
  if (!gc_flag_) {
    LEPUS_FreeAtom(context(), name_atom);
    LEPUS_FreeValue(context(), caller);
  }
  return ret;
}

std::string QuickContext::FormatExceptionMessage(const std::string& message,
                                                 const std::string& stack,
                                                 const std::string& prefix) {
  std::string ret(prefix);
  ret = ret + "main-thread.js exception: ";
  ret += message;

  ret += " backtrace:\n";
  ret += stack;

  return ret;
}

// private
std::string QuickContext::GetExceptionMessage(const char* prefix,
                                              int32_t* err_code) {
  LEPUSValue exception_val = LEPUS_GetException(context());
  HandleScope block_scope(context(), &exception_val, HANDLE_TYPE_LEPUS_VALUE);

  auto message = LepusErrorHelper::GetErrorMessage(context(), exception_val);
  auto stack = LepusErrorHelper::GetErrorStack(context(), exception_val);

  if (err_code) {
    *err_code = LepusErrorHelper::GetErrorCode(lepus_context_, exception_val);
  }

  if (!gc_flag_) LEPUS_FreeValue(lepus_context_, exception_val);
  return FormatExceptionMessage(message, stack, prefix);
}

void QuickContext::SetProperty(const char* name, LEPUSValue obj,
                               LEPUSValue val) {
  LEPUSValueHelper::SetProperty(lepus_context_, obj, name, val);
}
void QuickContext::RegisterGlobalProperty(const char* name, LEPUSValue val) {
  LEPUSContext* ctx = context();
  HandleScope func_scope(ctx);
  LEPUSAtom name_atom = LEPUS_NewAtom(context(), name);
  func_scope.PushLEPUSAtom(name_atom);
  LEPUS_SetGlobalVar(context(), name_atom, val, 0);

  if (!LEPUS_IsGCModeRT(runtime_)) {
    LEPUS_FreeAtom(context(), name_atom);
  }
}

void QuickContext::RegisterGlobalFunction(const char* name,
                                          LEPUSCFunction* func, int argc) {
  LEPUSValue c_func = LEPUS_NewCFunction(context(), func, name, argc);
  HandleScope func_scope(context(), &c_func, HANDLE_TYPE_LEPUS_VALUE);
  RegisterGlobalProperty(name, c_func);
}

LEPUSValue QuickContext::NewBindingFunction(CFunction func) {
  LEPUSValue binding_func =
      LEPUS_MKPTR(LEPUS_TAG_LEPUS_CPOINTER, reinterpret_cast<void*>(func));
  return LEPUS_NewCFunctionData(
      lepus_context_,
      [](LEPUSContext* ctx, LEPUSValue this_obj, int32_t argc,
         LEPUSValueConst* argv, int32_t magic, LEPUSValue* func_data) {
        auto* qctx = lepus::QuickContext::GetFromJsContext(ctx);
        CFunction func =
            reinterpret_cast<CFunction>(LEPUS_VALUE_GET_CPOINTER(func_data[0]));
        // 1. prepare args.
        char args_buf[sizeof(lepus::Value) * argc];
        lepus::Value* largv = reinterpret_cast<lepus::Value*>(args_buf);
        auto* env = lepus::QuickContextEnvWrapper::GetEnvFromJsContext(ctx);
        for (int32_t i = 0; i < argc; ++i) {
          // High frequency call
          LEPUSValue val = argv[i];
          if (LEPUS_IsLepusRef(val)) {
            new (largv + i) lepus::Value(
                lepus::LEPUSValueHelper::ConstructLepusRefToLynxValue(ctx,
                                                                      val));
          } else {
            new (largv + i)
                lepus::Value(env, LEPUS_VALUE_GET_INT64(val),
                             lepus::LEPUSValueHelper::CalculateTag(val));
          }
        }
        qctx->set_current_this(this_obj);
        // 2. call function
        LEPUSValue ret =
            LEPUSValueHelper::ToJsValue(ctx, func(qctx, largv, argc));

        // 3. free args.
        for (int32_t i = 0; i < argc; ++i) {
          largv[i].FreeValue();
        }
        qctx->set_current_this(LEPUS_UNDEFINED);
        return ret;
      },
      0, 0, 1, &binding_func);
}

void QuickContext::RegisterGlobalFunction(
    const runtime::RenderBindingFunction* funcs, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    auto& func = funcs[i];
    if (!func.for_lepusng) {
      continue;
    }
    auto c_func = NewBindingFunction(func.function);
    HandleScope block_scope{lepus_context_, &c_func, HANDLE_TYPE_LEPUS_VALUE};
    RegisterGlobalProperty(func.name, c_func);
  }
  return;
}

void QuickContext::RegisterObjectFunction(
    lepus::Value& obj, const runtime::RenderBindingFunction* funcs,
    size_t size) {
  for (size_t i = 0; i < size; ++i) {
    auto& func = funcs[i];
    if (!func.for_lepusng) {
      continue;
    }
    auto c_func = NewBindingFunction(func.function);
    HandleScope block_scope{lepus_context_, &c_func, HANDLE_TYPE_LEPUS_VALUE};
    LEPUSValueHelper::SetProperty(lepus_context_, WRAP_AS_JS_VALUE(obj.value()),
                                  func.name, c_func);
  }
  return;
}

void QuickContext::RegisterGlobalFunction(
    const QuickContextRawBindingFunction* funcs, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    RegisterGlobalFunction(funcs[i].name, funcs[i].function, funcs[i].argc);
  }
}

LEPUSValue QuickContext::SearchGlobalData(const std::string& name) {
  HandleScope func_scope(context());
  LEPUSAtom name_atom = LEPUS_NewAtom(context(), name.c_str());
  func_scope.PushLEPUSAtom(name_atom);
  LEPUSValue lepus_val = LEPUS_GetGlobalVar(context(), name_atom, 0);
  if (!gc_flag_) LEPUS_FreeAtom(context(), name_atom);
  return lepus_val;
}

std::string QuickContext::CompileScript(const std::string& source,
                                        const std::string& file_name,
                                        std::vector<uint8_t>& bytecode) {
  auto* ctx = context();
  if (!use_lepus_strict_mode_) {
    LEPUS_SetNoStrictMode(ctx);
  }
  LEPUSValue function =
      LEPUS_Eval(ctx, source.data(), source.size(), file_name.c_str(),
                 LEPUS_EVAL_FLAG_COMPILE_ONLY | LEPUS_EVAL_TYPE_GLOBAL);
  if (LEPUS_IsException(function)) {
    return "MTS compilation failed: " + GetExceptionMessage();
  }

  HandleScope scope(ctx, &function, HANDLE_TYPE_LEPUS_VALUE);
  size_t size = 0;
  auto* bytes =
      LEPUS_WriteObject(ctx, &size, function, LEPUS_WRITE_OBJ_BYTECODE);
  if (!gc_flag_) LEPUS_FreeValue(ctx, function);
  if (!bytes) {
    return "MTS bytecode serialization failed: " + GetExceptionMessage();
  }

  if (gc_flag_) scope.PushHandle(bytes, HANDLE_TYPE_DIR_HEAP_OBJ);
  bytecode.assign(bytes, bytes + size);
  if (!gc_flag_) lepus_free(ctx, bytes);
  return "";
}

bool QuickContext::DeSerialize(const runtime::ContextBundle& bundle,
                               bool reuse_context, Value* ret,
                               const char* file_name) {
  const auto& scripts =
      static_cast<const QuickContextBundle&>(bundle).scripts();
  if (reuse_context) {
    // TODO(nihao.royal): Support multiple scripts when LynxML reuses a context.
    if (scripts.empty()) {
      return false;
    }
    const auto& entry = scripts.front();
    Value result;
    if (!entry.IsBytecode()) {
      return EvalBuf(entry.source.data(), entry.source.size(),
                     ret ? *ret : result,
                     file_name ? file_name : entry.file_name.c_str(),
                     /*is_entry_script=*/true);
    }
    const auto& code = entry.bytecode;
    if (code.empty()) {
      return false;
    }
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_DO_SERIALIZE,
                "bytecodeSize", code.size());
    return EvalBinary(code.data(), code.size(), ret ? *ret : result, file_name);
  }

  top_level_functions_.clear();
  top_level_functions_.reserve(scripts.size());
  for (const auto& script : scripts) {
    TRACE_EVENT(
        LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_DO_SERIALIZE, "scriptSize",
        script.IsBytecode() ? script.bytecode.size() : script.source.size());
    LEPUSValue function;
    if (script.IsBytecode()) {
      function =
          LEPUS_EvalBinary(context(), script.bytecode.data(),
                           script.bytecode.size(), LEPUS_EVAL_BINARY_LOAD_ONLY);
    } else {
      function =
          LEPUS_Eval(context(), script.source.data(), script.source.size(),
                     script.file_name.c_str(),
                     LEPUS_EVAL_FLAG_COMPILE_ONLY | LEPUS_EVAL_TYPE_GLOBAL);
    }
    if (LEPUS_IsException(function)) {
      const auto message = GetExceptionMessage();
      LOGE("QuickContext failed to prepare script " << script.file_name << ": "
                                                    << message);
      continue;
    }
    HandleScope scope(context(), &function, HANDLE_TYPE_LEPUS_VALUE);
    // TODO(nihao.royal): Support debugging multiple LynxML scripts and
    // sources compiled before the inspector attaches.
    if (&script == &scripts.front() && script.IsBytecode()) {
      PrepareInspector(function, file_name);
    }
    top_level_functions_.push_back(
        MK_JS_LEPUS_VALUE(context(), std::move(function)));
  }
  return !top_level_functions_.empty();
}

bool QuickContext::EvalBinary(const uint8_t* buf, uint64_t size, Value& ret,
                              const char* file_name) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_EVAL_BINARY);

  LEPUSValue val = LEPUS_EvalBinary(context(), buf, static_cast<size_t>(size),
                                    LEPUS_EVAL_BINARY_LOAD_ONLY);
  HandleScope func_scope(context(), &val, HANDLE_TYPE_LEPUS_VALUE);
  if (LEPUS_IsException(val)) {
    std::string msg = GetExceptionMessage();
    LOGE("QuickContext EvalBinary error: " << msg);
    return false;
  }
  SetFunctionFileName(val, file_name);
  PrepareInspector(val, nullptr);
  ExecuteBinaryInternal(&ret, val);
  return true;
}

bool QuickContext::EvalBuf(const char* buf, uint64_t size, Value& ret,
                           const char* file_name, bool is_entry_script) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_EVAL_SCRIPT,
              [&](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("file_name", file_name);
                ctx.event()->add_debug_annotations("file_size",
                                                   std::to_string(size));
              });
  if (!use_lepus_strict_mode_) {
    LEPUS_SetNoStrictMode(context());
  }

  // Compile entries separately so only compilation errors abort loading.
  int flags = LEPUS_EVAL_TYPE_GLOBAL;
  if (is_entry_script) flags |= LEPUS_EVAL_FLAG_COMPILE_ONLY;
  LEPUSValue val =
      LEPUS_Eval(context(), buf, static_cast<size_t>(size), file_name, flags);
  HandleScope func_scope(context(), &val, HANDLE_TYPE_LEPUS_VALUE);
  if (LEPUS_IsException(val)) {
    std::string msg = GetExceptionMessage();
    LOGE("QuickContext EvalBuf error: " << msg);
    return false;
  }
  if (is_entry_script) {
    ExecuteBinaryInternal(&ret, val);
    return true;
  }
  EvalLepusPendingTask();
  ret = MK_JS_LEPUS_VALUE(lepus_context_, std::move(val));
  return true;
}

void QuickContext::EvalLepusPendingTask() {
  LEPUSContext* ctx = nullptr;
  int result = 0;
  while ((result = LEPUS_ExecutePendingJob(runtime_, &ctx))) {
    if (unlikely(ctx != context())) {
      continue;
    }
    if (result < 0) {
      const std::string log = GetExceptionMessage();
      LOGE(" Call exception: " << log);
      ReportErrorWithMsg(log, error::E_MTS_RUNTIME_ERROR);
    }
  }
  while (LEPUS_MoveUnhandledRejectionToException(context())) {
    std::string log = GetExceptionMessage();
    LOGE("unhandled rejection:" << log);
    ReportErrorWithMsg(log, error::E_MTS_RUNTIME_ERROR);
    // If we caught unhandled rejections, we should still return the
    // real return value of the call instead of undefined.
    // Explicitly fallthrough here.
  }
}

LEPUSValue QuickContext::InternalCall(LEPUSValue caller, LEPUSValue* args,
                                      size_t size) {
  LEPUSValue global = LEPUS_GetGlobalObject(context());
  LEPUSValue ret =
      LEPUS_Call(context(), caller, global, static_cast<int>(size), args);
  HandleScope func_scope(context(), &ret, HANDLE_TYPE_LEPUS_VALUE);
  if (!gc_flag_) LEPUS_FreeValue(context(), global);
  if (LEPUS_IsException(ret)) {
    int32_t err_code;
    const std::string log = GetExceptionMessage("", &err_code);
    LOGE(" Call exception: " << log);
    ReportErrorWithMsg(log, err_code);
    return LEPUS_UNDEFINED;
  }
  LEPUSContext* ctx = nullptr;
  int result = 0;
  while ((result = LEPUS_ExecutePendingJob(runtime_, &ctx))) {
    if (unlikely(ctx != context())) {
      continue;
    }
    if (result < 0) {
      const std::string log = GetExceptionMessage();
      LOGE(" Call exception: " << log);
      ReportErrorWithMsg(log, error::E_MTS_RUNTIME_ERROR);
      return LEPUS_UNDEFINED;
    }
  }
  while (LEPUS_MoveUnhandledRejectionToException(context())) {
    std::string log = GetExceptionMessage();
    LOGE("unhandled rejection:" << log);
    ReportErrorWithMsg(log, error::E_MTS_RUNTIME_ERROR);
    // If we caught unhandled rejections, we should still return the
    // real return value of the call instead of undefined.
    // Explicitly fallthrough here.
  }
  return ret;
}

LEPUSValue QuickContext::ReportSetConstValueError(const LEPUSValue& val,
                                                  LEPUSValue prop) {
  constexpr const char* s =
      "You have attempted to modify an object that is not modifiable."
      "Please manually assign the object before making any changes.";
  /*
    To prevent thrown exceptions from being caught resulting in red screen
    failure.
  */
  std::string error_msg{s};
  const char* prop_name = LEPUS_ToCString(lepus_context_, prop);
  error_msg =
      error_msg + "\nThe property name is :" + (prop_name ? prop_name : "");
  ReportErrorWithMsg(error_msg, error::E_MTS_RUNTIME_ERROR);
  LOGE(error_msg << ", the object content is "
                 << MK_JS_LEPUS_VALUE(lepus_context_, val));
  if (!gc_flag_) LEPUS_FreeCString(lepus_context_, prop_name);
  if (lynx::tasm::LynxEnv::GetInstance().IsLynxDebugEnabled()) {
    return LEPUS_ThrowTypeError(lepus_context_, "%s", error_msg.c_str());
  } else {
    return LEPUS_UNDEFINED;
  }
}

void QuickContext::set_debuginfo_outside(bool val) {
  debuginfo_outside_ = true;
}

bool QuickContext::debuginfo_outside() const { return debuginfo_outside_; }

void QuickContext::ApplyConfig(
    const std::shared_ptr<tasm::PageConfig>& page_config,
    const tasm::CompileOptions& options) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, QUICK_CONTEXT_APPLY_CONFIG,
              "enableStrictCheck", page_config->GetEnableLepusStrictCheck(),
              "stackSize", page_config->GetLepusQuickjsStackSize(),
              "debuginfoOutside", options.lepusng_debuginfo_outside_);

  SetEnableStrictCheck(page_config->GetEnableLepusStrictCheck());
  SetStackSize(page_config->GetLepusQuickjsStackSize());

  if (options.lepusng_debuginfo_outside_) {
    set_debuginfo_outside(true);
  }
  return;
}

bool QuickContextBundle::IsLepusNG() const { return true; }
bool QuickContextBundle::IsRTS() const { return false; }
bool QuickContextBundle::IsRTSNative() const { return false; }

bool QuickContextBundle::PrecompileSource() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "LepusNG.PrepareSource");
  for (auto& script : scripts_) {
    if (script.IsBytecode()) {
      continue;
    }
    thread_local QuickContext compiler(nullptr, true);
    auto error = compiler.CompileScript(script.source, script.file_name,
                                        script.bytecode);
    if (!error.empty()) {
      LOGE("Failed to precompile script " << script.file_name << ": " << error);
      continue;
    }
    std::string().swap(script.source);
    script.type = ScriptContent::Type::kBytecode;
  }
  scripts_.erase(std::remove_if(scripts_.begin(), scripts_.end(),
                                [](const ScriptContent& script) {
                                  return !script.IsBytecode();
                                }),
                 scripts_.end());
  return !scripts_.empty();
}

lepus::Value QuickContext::ReportFatalError(const std::string& error_message,
                                            bool exit, int32_t code) {
  if (exit) {
    LOGE("QuickContext::ReportFatalError: " << error_message);
    abort();
  }
  auto err = LEPUS_NewError(lepus_context_);
  if (LEPUS_IsError(lepus_context_, err)) {
    LEPUS_DefinePropertyValueStr(
        lepus_context_, err, "message",
        LEPUS_NewString(lepus_context_, error_message.c_str()),
        LEPUS_PROP_CONFIGURABLE | LEPUS_PROP_WRITABLE);
    LEPUS_DefinePropertyValueStr(
        lepus_context_, err, LepusErrorHelper::err_code_prop_,
        LEPUS_NewInt32(lepus_context_, code),
        LEPUS_PROP_CONFIGURABLE | LEPUS_PROP_ENUMERABLE);
  }

  return MK_JS_LEPUS_VALUE(lepus_context_, LEPUS_Throw(lepus_context_, err));
}

lepus::Value QuickContext::GetCurrentThis(lepus::Value* argv, int32_t offset) {
  return MK_JS_LEPUS_VALUE(context(), current_this_);
}

void QuickContext::EnableRuntimeLeakCheck(bool enable) {
  SetObjectCtxCheckStatus(context(), enable);
}

void QuickContext::BindCurrentThread() { LEPUS_PushObjectCheckTid(context()); }

void QuickContext::ReportExternalMemory(int64_t total_size,
                                        int64_t garbage_size) {
  auto lepus_context = context();
  if (lepus_context != nullptr) {
    auto lepus_runtime = LEPUS_GetRuntime(lepus_context);
    if (lepus_runtime != nullptr) {
      LEPUS_ReportExternalSize(lepus_runtime, total_size, garbage_size);
    }
  }
}

bool QuickContext::IsTracingGCEnabled() {
  auto lepus_context = context();
  if (lepus_context != nullptr) {
    return LEPUS_IsGCMode(lepus_context);
  }
  return false;
}

LEPUSLepusRefCallbacks QuickContext::GetLepusRefCall() {
  return {&LepusRefFreeCallBack,        &LepusRefGetPropertyCallBack,
          &LepusRefGetLengthCallBack,   &LepusConvertToObjectCallBack,
          &LepusRefSetPropertyCallBack, &LepusRefFreeStringCache,
          &LepusRefDeepEqualCallBack,   &LepusrefToString,
          &RefCountedObjVisitor};
}

#if ENABLE_TRACE_PERFETTO
void QuickContext::SetRuntimeProfiler(
    std::shared_ptr<runtime::profile::RuntimeProfiler> runtime_profile) {
  runtime_profiler_ = runtime_profile;
  runtime::profile::RuntimeProfilerManager::GetInstance()->AddRuntimeProfiler(
      runtime_profiler_);
}
void QuickContext::RemoveRuntimeProfiler() {
  runtime::profile::RuntimeProfilerManager::GetInstance()
      ->RemoveRuntimeProfiler(runtime_profiler_);
  runtime_profiler_ = nullptr;
}
#endif

void QuickContext::PrepareInspector(const char* file_name) {
  if (!top_level_functions_.empty()) {
    PrepareInspector(WRAP_AS_JS_VALUE(top_level_functions_.front().value()),
                     file_name);
  }
}

void QuickContext::PrepareInspector(const LEPUSValue& function,
                                    const char* file_name) {
  if (LEPUS_IsUndefined(function)) {
    return;
  }
  if (auto debug_delegate = debug_delegate_.lock()) {
    debug_delegate->OnTopLevelFunctionReady(function);
  }
  if (is_debug_enabled_ && file_name != nullptr && *file_name != '\0' &&
      (tasm::LynxEnv::GetInstance().IsDevToolConnected() ||
       tasm::LynxEnv::GetInstance().IsLogBoxEnabled())) {
    SetFunctionFileName(function, file_name);
  }
}

}  // namespace lepus
}  // namespace lynx
