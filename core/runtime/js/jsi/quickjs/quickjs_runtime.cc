// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/jsi/quickjs/quickjs_runtime.h"

#include <atomic>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "base/include/fml/time/timer.h"
#include "base/include/timer/time_utils.h"
#include "base/trace/native/trace_event.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/bytecode/js_cache_manager.h"
#include "core/runtime/js/bytecode/js_cache_tracker.h"
#include "core/runtime/js/bytecode/quickjs/bytecode/quickjs_bytecode_provider.h"
#include "core/runtime/js/bytecode/quickjs/quickjs_cache_generator.h"
#include "core/runtime/js/jsi/args_converter.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/runtime/js/jsi/quickjs/quickjs_api.h"
#if ENABLE_INSPECTOR
#include "core/runtime/js/jsi/quickjs/quickjs_bts_coverage.h"
#endif  // ENABLE_INSPECTOR
#include "core/runtime/js/jsi/quickjs/quickjs_exception.h"
#include "core/runtime/js/jsi/quickjs/quickjs_host_function.h"
#include "core/runtime/js/jsi/quickjs/quickjs_host_object.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/profile/quickjs/quickjs_runtime_profiler.h"
#include "core/runtime/trace/runtime_trace_event_def.h"
#include "core/services/event_report/event_tracker.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "core/services/watch_dog/watch_dog.h"
#include "quickjs/include/quickjs.h"
#ifdef OS_IOS
#include "gc/trace-gc.h"
#else
#include "quickjs/include/trace-gc.h"
#endif

namespace lynx {
namespace runtime {
namespace js {
using detail::QuickjsHelper;
using detail::QuickjsHostFunctionProxy;
using detail::QuickjsHostObjectProxy;
using detail::QuickjsJSValueValue;

namespace {
#if ENABLE_INSPECTOR
// DevTool publishes the callback table while JS threads read it.
std::atomic<const QuickjsBtsCoverageCallbacks *> bts_coverage_callbacks{
    nullptr};

void FinishBtsCoverage(const Runtime &runtime) {
  const auto *callbacks = GetQuickjsBtsCoverageCallbacks();
  if (callbacks && callbacks->finish) callbacks->finish(runtime);
}
#endif  // ENABLE_INSPECTOR

void reportLepusToCStringError(Runtime &rt, const std::string &func_name,
                               int tag) {
  std::string error =
      func_name + " LepusToCString nullptr error! LepusValue's type tag is " +
      std::to_string(tag);
  LOGE(error);
  rt.reportJSIException(BUILD_JSI_NATIVE_EXCEPTION(error));
}

bool SampleJSCoverageForPage() {
  // This function is called once while constructing a QuickjsRuntime. The
  // returned page-level decision is stored as a bool for the lifetime of the
  // runtime, so scripts on the same page consistently use the same evaluation
  // path without reading the environment or sampling again.
  //
  // A basis point is 1 / 10000: 0 disables coverage, 10000 enables it for
  // every page, and an intermediate value N samples N out of 10000 pages.
  const uint32_t basis_points =
      tasm::LynxEnv::GetInstance().GetJSCoveragePageSamplingBasisPoints();

  // Keep the two common rollout endpoints deterministic and avoid touching
  // the random source at all when sampling is fully disabled or enabled.
  if (basis_points == 0) {
    return false;
  }
  if (basis_points >= tasm::LynxEnv::kJSCoverageSamplingBasisPointsMax) {
    return true;
  }

  // Seed one pseudo-random engine per JS thread from the platform entropy
  // source, then reuse it across runtime constructions to keep sampling
  // inexpensive and avoid synchronization. uniform_int_distribution maps its
  // output to [0, 9999] without modulo bias, giving exactly
  // basis_points / 10000 sampling probability.
  thread_local std::mt19937 random_engine(std::random_device{}());
  std::uniform_int_distribution<uint32_t> distribution(
      0, tasm::LynxEnv::kJSCoverageSamplingBasisPointsMax - 1);
  return distribution(random_engine) < basis_points;
}
}  // namespace

#if ENABLE_INSPECTOR
bool IsQuickjsBtsCoverageSupported() {
#if defined(JS_ENGINE_TYPE)
  // V8 and JSVM builds do not support this recorder.
  return JS_ENGINE_TYPE != 0 && JS_ENGINE_TYPE != 3;
#else
  // DevTool tests can omit JS_ENGINE_TYPE.
  return true;
#endif
}

void SetQuickjsBtsCoverageCallbacks(
    const QuickjsBtsCoverageCallbacks *callbacks) {
  bts_coverage_callbacks.store(callbacks, std::memory_order_release);
}

const QuickjsBtsCoverageCallbacks *GetQuickjsBtsCoverageCallbacks() {
  return bts_coverage_callbacks.load(std::memory_order_acquire);
}
#endif  // ENABLE_INSPECTOR

QuickjsRuntime::QuickjsRuntime()
    : quickjs_runtime_wrapper_(nullptr),
      enable_js_coverage_(SampleJSCoverageForPage()) {
#if !defined(LYNX_UNIT_TEST) || !LYNX_UNIT_TEST || \
    defined(QUICKJS_CACHE_UNITTEST)
  static std::once_flag clear_cache_flag;
  std::call_once(clear_cache_flag, []() {
    cache::JsCacheManager::GetQuickjsInstance().ClearInvalidCache();
  });
#endif
};

QuickjsRuntime::~QuickjsRuntime() {
#if ENABLE_INSPECTOR
  FinishBtsCoverage(*this);
#endif  // ENABLE_INSPECTOR
  *is_runtime_destroyed_ = true;
  ClearHostContainers();
  if (quickjs_runtime_wrapper_) {
    quickjs_runtime_wrapper_->RemoveObserver(this);
  }
  context_.reset();
  LOGI("LYNX free quickjs context");
}

void QuickjsRuntime::BeforeDestroy() {
#if ENABLE_INSPECTOR
  FinishBtsCoverage(*this);
#endif  // ENABLE_INSPECTOR
  coverage_dump_timer_.reset();
  DumpCoverage();
}

void QuickjsRuntime::StartCoverageDumpTimer() {
  if (!enable_js_coverage_) {
    return;
  }

  if (!coverage_dump_timer_) {
    coverage_dump_timer_ = std::make_unique<fml::RepeatingTimer>(
        fml::MessageLoop::GetCurrent().GetTaskRunner());
  }
  coverage_dump_timer_->Start(fml::TimeDelta::FromSeconds(60 * 60),
                              [this]() { DumpCoverage(); });
}

void QuickjsRuntime::DumpCoverage() {
  if (!enable_js_coverage_) {
    return;
  }

  const int32_t instance_id = static_cast<int32_t>(getRuntimeId());
  size_t dump_length = 0;
  const uint64_t dump_start_us = base::CurrentTimeMicroseconds();
  const char *coverage_dump =
      JS_GetCoverageDumpString(getJSContext(), instance_id, &dump_length);
  const int dump_duration_ms = static_cast<int>(
      (base::CurrentTimeMicroseconds() - dump_start_us) / 1000);
  if (!coverage_dump) {
    LOGE("Failed to dump JS coverage for runtime: " << instance_id);
    return;
  }
  if (dump_length == 0) {
    JS_FreeCoverageDumpString(coverage_dump);
    return;
  }

  if (coverage_id_.empty()) {
    coverage_id_ = std::to_string(reinterpret_cast<uintptr_t>(this)) + "_" +
                   std::to_string(base::CurrentSystemTimeMicroseconds());
  }

  tasm::report::EventTrackerPlatformImpl::GetReportTaskRunner()->PostTask(
      [coverage_dump, dump_length, dump_duration_ms, instance_id,
       coverage_id = coverage_id_, page_url = GetPageUrl()]() {
        static constexpr char kJSCoverageEventName[] = "lynxsdk_bts_coverage";
        static constexpr char kJSCoverageIdKey[] = "coverage_id";
        static constexpr char kJSCoverageDataKey[] = "data";
        static constexpr char kJSCoverageDumpDurationKey[] = "dump_duration_ms";

        tasm::report::MoveOnlyEvent event;
        event.SetInstanceId(instance_id);
        event.SetName(kJSCoverageEventName);
        event.SetProps(kJSCoverageIdKey, coverage_id);
        event.SetProps(kJSCoverageDataKey,
                       std::string(coverage_dump, dump_length));
        event.SetProps(kJSCoverageDumpDurationKey, dump_duration_ms);
        event.SetProps(tasm::report::kPropURL, page_url);
        tasm::report::EventTrackerPlatformImpl::OnEvent(std::move(event));
        JS_FreeCoverageDumpString(coverage_dump);
      });
}

void QuickjsRuntime::InitRuntime(std::shared_ptr<JSIContext> sharedContext) {
  quickjs_runtime_wrapper_ =
      std::static_pointer_cast<QuickjsRuntimeInstance>(sharedContext->getVM());
  context_ = std::static_pointer_cast<QuickjsContextWrapper>(sharedContext);
  gc_flag_ = LEPUS_IsGCMode(getJSContext());
  quickjs_runtime_wrapper_->AddObserver(this);
  StartCoverageDumpTimer();
}

std::shared_ptr<VMInstance> QuickjsRuntime::getSharedVM() {
  return quickjs_runtime_wrapper_;
}

void QuickjsRuntime::EnterGCPauseSuppressionMode() {
  if (gc_flag_) quickjs_runtime_wrapper_->EnterGCPauseSuppressionMode();
}
void QuickjsRuntime::LeaveGCPauseSuppressionMode() {
  if (gc_flag_) quickjs_runtime_wrapper_->LeaveGCPauseSuppressionMode();
}

std::shared_ptr<VMInstance> QuickjsRuntime::createVM(
    const StartupData *) const {
  return CreateVM(nullptr, true);
}

std::shared_ptr<VMInstance> QuickjsRuntime::CreateVM(const StartupData *,
                                                     bool sync) {
  auto quickjs_runtime_wrapper = std::make_shared<QuickjsRuntimeInstance>();
  uint32_t mode = tasm::performance::MemoryMonitor::ScriptingEngineMode(false);
  quickjs_runtime_wrapper->InitQuickjsRuntime(sync, mode);
  return quickjs_runtime_wrapper;
}

std::shared_ptr<JSIContext> QuickjsRuntime::createContext(
    std::shared_ptr<VMInstance> vm) const {
  return CreateContext_(vm);
}

std::shared_ptr<JSIContext> QuickjsRuntime::getSharedContext() {
  return context_;
}

std::shared_ptr<QuickjsContextWrapper> QuickjsRuntime::CreateContext_(
    std::shared_ptr<VMInstance> vm) const {
  return std::make_shared<QuickjsContextWrapper>(vm);
}

LEPUSClassID QuickjsRuntime::getFunctionClassID() const {
  return quickjs_runtime_wrapper_->getFunctionId();
};

LEPUSClassID QuickjsRuntime::getObjectClassID() const {
  return quickjs_runtime_wrapper_->getObjectId();
};

void QuickjsRuntime::OnRuntimeGC(
    std::unordered_map<std::string, std::string> mem_info) {
  if (!observer_) {
    return;
  }
  mem_info.emplace(tasm::performance::kRuntimeId,
                   std::to_string(getRuntimeId()));
  mem_info.emplace(tasm::performance::kRuntimeGroupId, getGroupId());
  observer_->OnRuntimeGC(std::move(mem_info));
}

base::expected<Value, JSINativeException> QuickjsRuntime::evaluateJavaScript(
    const std::shared_ptr<const Buffer> &buffer, const std::string &source_url,
    int start_line_offset) {
  LOGI("QuickjsRuntime::evaluateJavaScript: " << source_url);
  std::string filename = AddPrefixToUrlIfNeeded(source_url);
  TRACE_EVENT(LYNX_TRACE_CATEGORY, EVALUATE_JAVA_SCRIPT, "url", filename,
              "runtime_id", getRuntimeId());
  auto eval_res = QuickjsHelper::evalBuf(
      this, context_->getContext(),
      reinterpret_cast<const char *>(buffer->data()), buffer->size(),
      filename.c_str(), LEPUS_EVAL_TYPE_GLOBAL, start_line_offset,
      enable_js_coverage_);
  if (!eval_res.has_value()) {
    LOGE("QuickjsRuntime::evaluateJavaScript failed:"
         << eval_res.error().ToString());
    return eval_res;
  }
  LOGI("QuickjsRuntime::evaluateJavaScript finished successfully.");
  return eval_res;
}

base::expected<Value, JSINativeException>
QuickjsRuntime::evaluateJavaScriptBytecode(
    const std::shared_ptr<const Buffer> &buffer,
    const std::string &source_url) {
  LOGI("QuickjsRuntime::evaluateJavaScriptBytecode: " << source_url);
  std::string filename = AddPrefixToUrlIfNeeded(source_url);
  TRACE_EVENT(LYNX_TRACE_CATEGORY, EVALUATE_JAVA_SCRIPT_BYTECODE, "source_url",
              filename, "runtime_id", getRuntimeId());
  auto eval_res = QuickjsHelper::evalBin(
      this, context_->getContext(),
      reinterpret_cast<const char *>(buffer->data()), buffer->size(),
      filename.c_str(), LEPUS_EVAL_TYPE_GLOBAL);
  if (!eval_res.has_value()) {
    LOGE("QuickjsRuntime::evaluateJavaScriptBytecode failed:"
         << eval_res.error().ToString());
    reportJSIException(eval_res.error());
    return eval_res;
  }
  LOGI("QuickjsRuntime::evaluateJavaScriptBytecode finished successfully.");
  return eval_res;
}

std::unique_ptr<const PreparedJavaScript> QuickjsRuntime::prepareJavaScript(
    const std::shared_ptr<const Buffer> &buffer, std::string source_url,
    int start_line_offset) {
  std::shared_ptr<Buffer> cache;
#if !defined(LYNX_UNIT_TEST) || !LYNX_UNIT_TEST || \
    defined(QUICKJS_CACHE_UNITTEST)
  const auto cost_start = base::CurrentTimeMilliseconds();
  auto error_code = cache::JsCacheErrorCode::NO_ERROR;
  if (IsJavaScriptBytecode(buffer)) {
    auto ret = PrepareJavaScriptBytecode(buffer, source_url, error_code);
    cache::JsCacheTracker::OnPrepareJS(
        JSRuntimeType::quickjs, source_url, ret != nullptr,
        cache::JsScriptType::BINARY,
        base::CurrentTimeMilliseconds() - cost_start, error_code);
    return ret;
  }
  // TODO(zhenziqi) consider compile js files in this function
  // Coverage instrumentation is generated for the sampled runtime while
  // compiling source and must not be reused by another page. Keep `cache` null
  // for sampled pages, while retaining `buffer` as Source() in the
  // QuickjsJavaScriptPreparation below. evaluatePreparedJavaScript() will then
  // skip Bytecode(), fall through to Source(), and compile it through
  // LEPUS_Eval_WITH_COVERAGE. This path neither reads nor generates a shared
  // bytecode cache.
  if (!enable_js_coverage_) {
    cache = GetBytecode(buffer, source_url, start_line_offset);
  }
  cache::JsCacheTracker::OnPrepareJS(
      JSRuntimeType::quickjs, source_url, false,
      cache ? cache::JsScriptType::LOCAL_BINARY : cache::JsScriptType::SOURCE,
      base::CurrentTimeMilliseconds() - cost_start, error_code);
#endif
  return std::make_unique<QuickjsJavaScriptPreparation>(
      buffer, cache, std::move(source_url), start_line_offset);
}

base::expected<Value, JSINativeException>
QuickjsRuntime::evaluatePreparedJavaScript(const PreparedJavaScript &js) {
  const QuickjsJavaScriptPreparation *preparation =
      static_cast<const QuickjsJavaScriptPreparation *>(&js);
  LOGI("QuickjsRuntime::evaluatePreparedJavaScript start: "
       << preparation->source_url);

  base::expected<Value, JSINativeException> eval_res;
  if (const auto bytecode = preparation->Bytecode()) {
#if ENABLE_INSPECTOR
    // Coverage counters are inserted during source compilation. Use the
    // retained source so this evaluation can join the recording.
    if (const auto *callbacks = GetQuickjsBtsCoverageCallbacks();
        callbacks && callbacks->record) {
      if (const auto source = preparation->Source()) {
        return evaluateJavaScript(source, preparation->source_url,
                                  preparation->start_line_offset);
      }
    }
#endif  // ENABLE_INSPECTOR
    eval_res = evaluateJavaScriptBytecode(bytecode, preparation->source_url);
    if (eval_res.has_value()) {
      return eval_res;
    }
#if !defined(LYNX_UNIT_TEST) || !LYNX_UNIT_TEST || \
    defined(QUICKJS_CACHE_UNITTEST)
    const auto source = preparation->Source();
    if (GetEnableUserBytecode() && source) {
      std::vector<std::unique_ptr<cache::CacheGenerator>> generators;
      generators.push_back(std::make_unique<cache::QuickjsCacheGenerator>(
          preparation->source_url, source, preparation->start_line_offset));
      cache::JsCacheManager::GetQuickjsInstance().RequestCacheGeneration(
          GetBytecodeSourceUrl(), std::move(generators), true);
    }
#endif
  }

  if (const auto source = preparation->Source()) {
    eval_res = evaluateJavaScript(source, preparation->source_url,
                                  preparation->start_line_offset);
  }
  if (!eval_res.has_value()) {
    LOGE("QuickjsRuntime::evaluatePreparedJavaScript failed:"
         << eval_res.error().ToString());
  }
  return eval_res;
}

Object QuickjsRuntime::global() {
  LEPUSValue global_obj = LEPUS_GetGlobalObject(context_->getContext());
  auto ret = QuickjsHelper::createJSValue(context_->getContext(), global_obj);
  return ret;
}

LEPUSValue QuickjsRuntime::valueRef(const Value &value) {
  switch (value.kind()) {
    case Value::ValueKind::UndefinedKind:
      return LEPUS_UNDEFINED;
    case Value::ValueKind::NullKind:
      return LEPUS_NULL;
    case Value::ValueKind::BooleanKind:
      return LEPUS_NewBool(context_->getContext(), value.getBool());
    case Value::ValueKind::NumberKind:
      return LEPUS_NewFloat64(context_->getContext(), value.getNumber());
    case Value::ValueKind::SymbolKind:
      return QuickjsHelper::symbolRef(value.getSymbol(*this));
    case Value::ValueKind::StringKind:
      return QuickjsHelper::stringRef(value.getString(*this));
    case Value::ValueKind::ObjectKind:
      return QuickjsHelper::objectRef(value.getObject(*this));
  }
}

Runtime::PointerValue *QuickjsRuntime::cloneSymbol(
    const Runtime::PointerValue *pv) {
  if (!pv) {
    return nullptr;
  }
  const QuickjsJSValueValue *symbol =
      static_cast<const QuickjsJSValueValue *>(pv);
  return QuickjsHelper::makeJSValueValue(
      context_->getContext(),
      LEPUS_DupValue(context_->getContext(), symbol->Get()));
}

Runtime::PointerValue *QuickjsRuntime::cloneString(
    const Runtime::PointerValue *pv) {
  if (!pv) {
    return nullptr;
  }
  const QuickjsJSValueValue *string =
      static_cast<const QuickjsJSValueValue *>(pv);
  return QuickjsHelper::makeStringValue(
      context_->getContext(),
      LEPUS_DupValue(context_->getContext(), string->Get()));
}

Runtime::PointerValue *QuickjsRuntime::cloneObject(
    const Runtime::PointerValue *pv) {
  if (!pv) {
    return nullptr;
  }
  const QuickjsJSValueValue *object =
      static_cast<const QuickjsJSValueValue *>(pv);
  return QuickjsHelper::makeObjectValue(
      context_->getContext(),
      LEPUS_DupValue(context_->getContext(), object->Get()));
}

Runtime::PointerValue *QuickjsRuntime::clonePropNameID(
    const Runtime::PointerValue *pv) {
  if (!pv) {
    return nullptr;
  }
  const QuickjsJSValueValue *string =
      static_cast<const QuickjsJSValueValue *>(pv);
  return QuickjsHelper::makeStringValue(
      context_->getContext(),
      LEPUS_DupValue(context_->getContext(), string->Get()));
}

PropNameID QuickjsRuntime::createPropNameIDFromAscii(const char *str,
                                                     size_t length) {
  LEPUSValue value = LEPUS_NewStringLen(context_->getContext(), str, length);
  auto res = QuickjsHelper::createPropNameID(context_->getContext(), value);
  return res;
}

PropNameID QuickjsRuntime::createPropNameIDFromUtf8(const uint8_t *utf8,
                                                    size_t length) {
  LEPUSValue value = LEPUS_NewStringLen(
      context_->getContext(), reinterpret_cast<const char *>(utf8), length);
  auto res = QuickjsHelper::createPropNameID(context_->getContext(), value);
  return res;
}

PropNameID QuickjsRuntime::createPropNameIDFromString(const String &str) {
  return QuickjsHelper::createPropNameID(
      context_->getContext(),
      LEPUS_DupValue(context_->getContext(), QuickjsHelper::stringRef(str)));
}

std::string QuickjsRuntime::utf8(const PropNameID &sym) {
  return QuickjsHelper::LEPUSStringToSTLString(context_->getContext(),
                                               QuickjsHelper::valueRef(sym));
}

bool QuickjsRuntime::compare(const PropNameID &a, const PropNameID &b) {
  std::string aa = QuickjsHelper::LEPUSStringToSTLString(
      context_->getContext(), QuickjsHelper::valueRef(a));
  std::string bb = QuickjsHelper::LEPUSStringToSTLString(
      context_->getContext(), QuickjsHelper::valueRef(b));
  return aa == bb;
}

std::optional<std::string> QuickjsRuntime::symbolToString(
    const Symbol &symbol) {
  auto str = Value(*this, symbol).toString(*this);
  if (!str) {
    return std::optional<std::string>();
  }
  return str->utf8(*this);
}

String QuickjsRuntime::createStringFromAscii(const char *str, size_t length) {
  return this->createStringFromUtf8(reinterpret_cast<const uint8_t *>(str),
                                    length);
}

String QuickjsRuntime::createStringFromUtf8(const uint8_t *str, size_t length) {
  LEPUSValue value = LEPUS_NewStringLen(
      context_->getContext(), reinterpret_cast<const char *>(str), length);
  auto ret = QuickjsHelper::createString(context_->getContext(), value);
  return ret;
}

std::string QuickjsRuntime::utf8(const String &string) {
  return QuickjsHelper::LEPUSStringToSTLString(
      context_->getContext(), QuickjsHelper::stringRef(string));
}

Object QuickjsRuntime::createObject() {
  LEPUSValue value = LEPUS_NewObject(context_->getContext());
  //  LOGE( "LYNX" << "QuickjsRuntime::createObject() ptr=" <<
  //  LEPUS_VALUE_GET_PTR(value));
  return QuickjsHelper::createObject(context_->getContext(), value);
}

Object QuickjsRuntime::createObject(std::shared_ptr<HostObject> ho) {
  return QuickjsHostObjectProxy::createObject(this, std::move(ho));
}

std::weak_ptr<HostObject> QuickjsRuntime::getHostObject(const Object &object) {
  LEPUSValue obj = QuickjsHelper::objectRef(object);
  auto metadata = static_cast<detail::QuickjsHostObjectProxy *>(
      LEPUS_GetOpaque(obj, getObjectClassID()));
  DCHECK(metadata);
  return metadata->GetHost();
}

std::optional<Value> QuickjsRuntime::getProperty(const Object &object,
                                                 const PropNameID &name) {
  LEPUSValue v = QuickjsHelper::objectRef(object);
  LEPUSContext *ctx = context_->getContext();

  const char *prop = LEPUS_ToCString(ctx, QuickjsHelper::valueRef(name));
  if (!prop) {
    int64_t tag = LEPUS_VALUE_GET_TAG(QuickjsHelper::valueRef(name));
    reportLepusToCStringError(*this, "QuickjsRuntime::getProperty",
                              static_cast<int>(tag));
    return QuickjsHelper::createValue(LEPUS_UNDEFINED, this);
  }
  LEPUSValue result;
  if (gc_flag_) {
    HandleScope func_scope(ctx, static_cast<void *>(&prop),
                           HANDLE_TYPE_CSTRING);
    result = LEPUS_GetPropertyStr(context_->getContext(), v, prop);
  } else {
    result = LEPUS_GetPropertyStr(context_->getContext(), v, prop);
    LEPUS_FreeCString(context_->getContext(), prop);
  }
  QuickjsException::ReportExceptionIfNeeded(*this, result);
  auto ret = QuickjsHelper::createValue(result, this);
  return ret;
}

std::optional<Value> QuickjsRuntime::getProperty(const Object &object,
                                                 const String &name) {
  LEPUSValue v = QuickjsHelper::objectRef(object);
  LEPUSContext *ctx = context_->getContext();

  const char *prop = LEPUS_ToCString(ctx, QuickjsHelper::stringRef(name));
  if (!prop) {
    int64_t tag = LEPUS_VALUE_GET_TAG(QuickjsHelper::stringRef(name));
    reportLepusToCStringError(*this, "QuickjsRuntime::getProperty",
                              static_cast<int>(tag));
    return QuickjsHelper::createValue(LEPUS_UNDEFINED, this);
  }
  LEPUSValue result;
  if (gc_flag_) {
    HandleScope func_scope(ctx, static_cast<void *>(&prop),
                           HANDLE_TYPE_CSTRING);
    result = LEPUS_GetPropertyStr(context_->getContext(), v, prop);
  } else {
    result = LEPUS_GetPropertyStr(context_->getContext(), v, prop);
    LEPUS_FreeCString(context_->getContext(), prop);
  }
  QuickjsException::ReportExceptionIfNeeded(*this, result);
  auto ret = QuickjsHelper::createValue(result, this);
  return ret;
}

bool QuickjsRuntime::hasProperty(const Object &object, const PropNameID &name) {
  LEPUSValue value = QuickjsHelper::objectRef(object);
  LEPUSContext *ctx = context_->getContext();
  const char *n = LEPUS_ToCString(ctx, QuickjsHelper::valueRef(name));
  if (!n) {
    int64_t tag = LEPUS_VALUE_GET_TAG(QuickjsHelper::valueRef(name));
    reportLepusToCStringError(*this, "QuickjsRuntime::hasProperty",
                              static_cast<int>(tag));
    return false;
  }
  HandleScope func_scope(ctx, &n, HANDLE_TYPE_CSTRING);
  LEPUSAtom atom = LEPUS_NewAtom(ctx, n);
  func_scope.PushLEPUSAtom(atom);
  auto ret = LEPUS_HasProperty(ctx, value, atom);

  if (!LEPUS_IsGCMode(ctx)) {
    LEPUS_FreeCString(ctx, n);
    LEPUS_FreeAtom(ctx, atom);
  }
  return ret;
}

bool QuickjsRuntime::hasProperty(const Object &object, const String &name) {
  return hasProperty(object, reinterpret_cast<const PropNameID &>(name));
}

bool QuickjsRuntime::setPropertyValue(Object &object, const PropNameID &name,
                                      const Value &value) {
  LEPUSValue obj = QuickjsHelper::objectRef(object);
  LEPUSContext *ctx = context_->getContext();
  LEPUSValue property = LEPUS_DupValue(ctx, valueRef(value));
  const char *property_str =
      LEPUS_ToCString(ctx, QuickjsHelper::valueRef(name));
  if (!property_str) {
    int64_t tag = LEPUS_VALUE_GET_TAG(QuickjsHelper::valueRef(name));
    reportLepusToCStringError(*this, "QuickjsRuntime::setPropertyValue",
                              static_cast<int>(tag));
    return false;
  }
  HandleScope func_scope(ctx, static_cast<void *>(&property_str),
                         HANDLE_TYPE_CSTRING);
  int ret = LEPUS_SetPropertyStr(ctx, obj, property_str, property);

  if (!gc_flag_) LEPUS_FreeCString(ctx, property_str);
  if (ret == -1) {
    // TODO
    LOGE("setPropertyValue error" << name.utf8(*this));
  }
  return true;
}

bool QuickjsRuntime::setPropertyValue(Object &object, const String &name,
                                      const Value &value) {
  return setPropertyValue(object, reinterpret_cast<const PropNameID &>(name),
                          value);
}

bool QuickjsRuntime::isArray(const Object &object) const {
  return LEPUS_IsArray(context_->getContext(),
                       QuickjsHelper::objectRef(object));
}

bool QuickjsRuntime::isArrayBuffer(const Object &object) const {
  return LEPUS_IsArrayBuffer(QuickjsHelper::objectRef(object));
}

bool QuickjsRuntime::isFunction(const Object &object) const {
  return LEPUS_IsFunction(context_->getContext(),
                          QuickjsHelper::objectRef(object));
}

bool QuickjsRuntime::isHostObject(const Object &object) const {
  LEPUSValue value = QuickjsHelper::objectRef(object);
  return LEPUS_GetOpaque(value, getObjectClassID()) != nullptr;
}

bool QuickjsRuntime::isHostFunction(const Function &function) const {
  LEPUSValue value = QuickjsHelper::objectRef(function);
  return LEPUS_GetOpaque(value, getFunctionClassID()) != nullptr;
}

std::optional<Array> QuickjsRuntime::getPropertyNames(const Object &object) {
  LEPUSValue obj = QuickjsHelper::objectRef(object);
  LEPUSPropertyEnum *tab_exotic;
  uint32_t exotic_count = 0;
  LEPUSAtom atom;
  uint32_t i;
  LEPUS_GetOwnPropertyNames(
      context_->getContext(), &tab_exotic, &exotic_count, obj,
      LEPUS_GPN_STRING_MASK | LEPUS_GPN_SYMBOL_MASK | LEPUS_GPN_ENUM_ONLY);
  HandleScope func_scope(context_->getContext(), tab_exotic,
                         HANDLE_TYPE_DIR_HEAP_OBJ);
  auto result = createArray(exotic_count);
  if (!result) {
    return std::optional<Array>();
  }
  for (i = 0; i < exotic_count; i++) {
    atom = tab_exotic[i].atom;
    LEPUSValue name = LEPUS_AtomToValue(context_->getContext(), atom);
    if (!(*result).setValueAtIndex(
            *this, i,
            QuickjsHelper::createString(context_->getContext(), name))) {
      return std::optional<Array>();
    }
  }
  uint32_t j;
  if (tab_exotic && !gc_flag_) {
    for (j = 0; j < exotic_count; j++)
      LEPUS_FreeAtom(context_->getContext(), tab_exotic[j].atom);
    lepus_free(context_->getContext(), tab_exotic);
  }
  return result;
}

std::optional<Array> QuickjsRuntime::createArray(size_t length) {
  // https://tc39.es/ecma262/#sec-arraycreate
  if (length > std::numeric_limits<uint32_t>::max()) {
    // TODO(wangqingyu): Should throw a RangeError exception.
    return std::nullopt;
  }
  LEPUSValue arr = LEPUS_NewArray(context_->getContext());
  HandleScope block_scope(context_->getContext(), &arr,
                          HANDLE_TYPE_LEPUS_VALUE);
  LEPUS_SetPropertyStr(
      context_->getContext(), arr, "length",
      LEPUS_NewFloat64(context_->getContext(), static_cast<double>(length)));
  return QuickjsHelper::createObject(context_->getContext(), arr)
      .getArray(*this);
}

// create BigInt object and and store value with key named "__lynx_val__", then
// add "toString" method to js object
std::optional<BigInt> QuickjsRuntime::createBigInt(const std::string &value,
                                                   Runtime &rt) {
  LEPUSValue obj = LEPUS_NewObject(context_->getContext());
  LEPUSContext *context = context_->getContext();
  auto piper_obj = QuickjsHelper::createObject(context, obj);

  // store value with key
  const std::string key = "__lynx_val__";
  String value_str = String::createFromUtf8(rt, value);
  // Must call the LEPUS_DupValue() to copy value before setting properties
  // otherwise it will crash
  LEPUS_DefinePropertyValueStr(context, obj, key.c_str(),
                               LEPUS_DupValue(context, valueRef(value_str)),
                               LEPUS_PROP_C_W_E);

  // create "toString" function
  const std::string to_str = "toString";
  const PropNameID prop = PropNameID::forUtf8(rt, to_str);
  const Value fun_value = Function::createFromHostFunction(
      rt, prop, 0,
      [value](Runtime &rt, const Value &thisVal, const Value *args,
              size_t count) {
        String res = String::createFromUtf8(rt, value);

        return Value(rt, res);
      });

  // add "toString" property to js object as a function
  LEPUS_DefinePropertyValueStr(context, obj, to_str.c_str(),
                               LEPUS_DupValue(context, valueRef(fun_value)),
                               LEPUS_PROP_C_W_E);

  // add "valueOf", "toJSON" property to js object as a function
  const std::string value_of = "valueOf";
  LEPUS_DefinePropertyValueStr(context, obj, value_of.c_str(),
                               LEPUS_DupValue(context, valueRef(fun_value)),
                               LEPUS_PROP_C_W_E);

  const std::string to_json = "toJSON";
  LEPUS_DefinePropertyValueStr(context, obj, to_json.c_str(),
                               LEPUS_DupValue(context, valueRef(fun_value)),
                               LEPUS_PROP_C_W_E);

  return std::move(piper_obj).getBigInt(rt);
}

ArrayBuffer QuickjsRuntime::createArrayBufferCopy(const uint8_t *bytes,
                                                  size_t byte_length) {
  LEPUSValue array_buffer = LEPUS_UNDEFINED;
  if (byte_length == 0) {
    uint8_t bytes_array_buffer[1] = {0};
    array_buffer = LEPUS_NewArrayBufferCopy(context_->getContext(),
                                            bytes_array_buffer, byte_length);
  } else if (bytes) {
    array_buffer =
        LEPUS_NewArrayBufferCopy(context_->getContext(), bytes, byte_length);
  }
  if (!QuickjsException::ReportExceptionIfNeeded(*this, array_buffer) ||
      LEPUS_VALUE_GET_TAG(array_buffer) == LEPUS_TAG_UNDEFINED ||
      LEPUS_VALUE_GET_TAG(array_buffer) == LEPUS_TAG_NULL) {
    return ArrayBuffer(*this);
  }
  return QuickjsHelper::createObject(context_->getContext(), array_buffer)
      .getArrayBuffer(*this);
}

ArrayBuffer QuickjsRuntime::createArrayBufferNoCopy(
    std::unique_ptr<const uint8_t[]> bytes, size_t byte_length) {
  LEPUSFreeArrayBufferDataFunc *free_func = [](LEPUSRuntime *rt, void *opaque,
                                               void *ptr) {
    if (rt && ptr) {
      delete[] static_cast<uint8_t *>(ptr);
    }
  };
  LEPUSValue array_buffer = LEPUS_UNDEFINED;
  if (byte_length == 0) {
    array_buffer =
        LEPUS_NewArrayBuffer(context_->getContext(), new uint8_t[]{0},
                             byte_length, free_func, nullptr, false);
  } else if (bytes) {
    const uint8_t *raw_buffer = bytes.release();
    array_buffer = LEPUS_NewArrayBuffer(context_->getContext(),
                                        const_cast<uint8_t *>(raw_buffer),
                                        byte_length, free_func, nullptr, false);
  }
  if (!QuickjsException::ReportExceptionIfNeeded(*this, array_buffer) ||
      LEPUS_VALUE_GET_TAG(array_buffer) == LEPUS_TAG_UNDEFINED ||
      LEPUS_VALUE_GET_TAG(array_buffer) == LEPUS_TAG_NULL) {
    return ArrayBuffer(*this);
  }
  return QuickjsHelper::createObject(context_->getContext(), array_buffer)
      .getArrayBuffer(*this);
}

std::optional<size_t> QuickjsRuntime::size(const Array &array) {
  LEPUSValue arr = QuickjsHelper::objectRef(array);
  LEPUSValue jsLength =
      LEPUS_GetPropertyStr(context_->getContext(), arr, "length");
  // The "length" property may be produced by a getter (Proxy or
  // Object.defineProperty) and is not guaranteed to be a non-negative
  // integer. LEPUS_VALUE_GET_INT is a raw bit reinterpret cast, so
  // reading it without checking the tag would yield garbage for
  // doubles / NaN / negatives, which then becomes a huge size_t.
  if (!LEPUS_IsNumber(jsLength)) {
    return std::nullopt;
  }
  int64_t len = 0;
  if (LEPUS_ToInt64(context_->getContext(), &len, jsLength) != 0 ||
      len < 0 || len > static_cast<int64_t>(UINT32_MAX)) {
    return std::nullopt;
  }
  return static_cast<size_t>(len);
}

size_t QuickjsRuntime::size(const ArrayBuffer &buffer) {
  size_t length = 0;
  LEPUS_GetArrayBuffer(context_->getContext(), &length,
                       QuickjsHelper::objectRef(buffer));
  return length;
}

uint8_t *QuickjsRuntime::data(const ArrayBuffer &array_buffer) {
  size_t length = 0;
  uint8_t *bytes = LEPUS_GetArrayBuffer(context_->getContext(), &length,
                                        QuickjsHelper::objectRef(array_buffer));
  return bytes;
}

size_t QuickjsRuntime::copyData(const ArrayBuffer &array_buffer,
                                uint8_t *dest_buf, size_t dest_len) {
  size_t src_len = array_buffer.length(*this);
  if (dest_len < src_len) {
    return 0;
  }
  size_t length = 0;
  uint8_t *bytes = LEPUS_GetArrayBuffer(context_->getContext(), &length,
                                        QuickjsHelper::objectRef(array_buffer));
  memcpy(dest_buf, bytes, length);
  return src_len;
}

std::optional<Value> QuickjsRuntime::getValueAtIndex(const Array &array,
                                                     size_t i) {
  LEPUSValue arr = QuickjsHelper::objectRef(array);
  if (!LEPUS_IsArray(context_->getContext(), arr)) {
    LOGE("getValueAtIndex error. array is not an array");
    return Value(nullptr);
  }
  LEPUSValue value = LEPUS_GetPropertyUint32(context_->getContext(), arr,
                                             static_cast<uint32_t>(i));
  //  LOGE( "LYNX getValueAtIndex jsvalueptr=" <<
  //  LEPUS_VALUE_GET_PTR(value));
  auto ret = QuickjsHelper::createValue(value, this);
  return ret;
}

bool QuickjsRuntime::setValueAtIndexImpl(Array &array, size_t i,
                                         const Value &value) {
  LEPUSValue obj = QuickjsHelper::objectRef(array);
  //  LOGE( "LYNX setValueAtIndexImpl jsvalueptr=" <<
  //  LEPUS_VALUE_GET_PTR(obj));
  LEPUS_DefinePropertyValueUint32(
      context_->getContext(), obj, static_cast<uint32_t>(i),
      LEPUS_DupValue(context_->getContext(), valueRef(value)),
      LEPUS_PROP_C_W_E);
  return true;
}

Function QuickjsRuntime::createFunctionFromHostFunction(const PropNameID &name,
                                                        unsigned int paramCount,
                                                        HostFunctionType func) {
  LEPUSValue quick_func =
      QuickjsHostFunctionProxy::createFunctionFromHostFunction(
          this, context_->getContext(), name, paramCount, std::move(func));
  //  LOGE( "LYNX" << "createFunctionFromHostFunction ptr=" <<
  //  LEPUS_VALUE_GET_PTR(quick_func));
  return QuickjsHelper::createObject(context_->getContext(), quick_func)
      .getFunction(*this);
}

std::optional<Value> QuickjsRuntime::call(const Function &function,
                                          const Value &jsThis,
                                          const Value *args, size_t count) {
  LYNX_JS_CALL_TIMEOUT_GUARD();
  auto converter = ArgsConverter<LEPUSValue>(
      count, args, [this](const auto &value) { return valueRef(value); });
  return QuickjsHelper::call(
      this, function,
      jsThis.isUndefined() ? QuickjsHelper::createObject(context_->getContext(),
                                                         LEPUS_UNINITIALIZED)
                           : jsThis.getObject(*this),
      converter, count);
}

std::optional<Value> QuickjsRuntime::callAsConstructor(const Function &function,
                                                       const Value *args,
                                                       size_t count) {
  LYNX_JS_CALL_TIMEOUT_GUARD();
  auto converter = ArgsConverter<LEPUSValue>(
      count, args, [this](const auto &value) { return valueRef(value); });
  return QuickjsHelper::callAsConstructor(this,
                                          QuickjsHelper::objectRef(function),
                                          converter, static_cast<int>(count));
}

Runtime::ScopeState *QuickjsRuntime::pushScope() {
  return Runtime::pushScope();
}

void QuickjsRuntime::popScope(Runtime::ScopeState *state) {
  Runtime::popScope(state);
}

bool QuickjsRuntime::strictEquals(const Symbol &a, const Symbol &b) const {
  return LEPUS_VALUE_GET_PTR(QuickjsHelper::symbolRef(a)) ==
         LEPUS_VALUE_GET_PTR(QuickjsHelper::symbolRef(b));
}

bool QuickjsRuntime::strictEquals(const String &a, const String &b) const {
  // LEPUS_StrictEq does the following for comparing two strings:
  //   1. Check if ptr are equals
  //     1.1 Return true if equals
  //   2. Check if they are atoms
  //     2.1 Return false if both are atoms
  //   3. Do the real string compare
  //   4. Free two strings
  // Thus, we should DupValue before calling LEPUS_StrictEq
  LEPUSContext *context = context_->getContext();
  return LEPUS_StrictEq(context,
                        LEPUS_DupValue(context, QuickjsHelper::stringRef(a)),
                        LEPUS_DupValue(context, QuickjsHelper::stringRef(b)));
}

bool QuickjsRuntime::strictEquals(const Object &a, const Object &b) const {
  return LEPUS_VALUE_GET_PTR(QuickjsHelper::objectRef(a)) ==
         LEPUS_VALUE_GET_PTR(QuickjsHelper::objectRef(b));
}

bool QuickjsRuntime::instanceOf(const Object &o, const Function &f) {
  int ret =
      LEPUS_IsInstanceOf(context_->getContext(), QuickjsHelper::objectRef(o),
                         QuickjsHelper::objectRef(f));
  return ret == 1;
}

void QuickjsRuntime::InitInspector(
    const std::shared_ptr<InspectorRuntimeObserverNG> &observer) {
  if (observer != nullptr) {
    constexpr char kKeyEngineQuickjs[] = "PrimJS";
    auto inspector_manager =
        observer->CreateRuntimeInspectorManager(kKeyEngineQuickjs);
    if (inspector_manager != nullptr) {
      inspector_manager_ = std::unique_ptr<QuickjsInspectorManager>(
          static_cast<QuickjsInspectorManager *>(inspector_manager.release()));
      inspector_manager_->InitInspector(this, observer);
    }
  }
}

void QuickjsRuntime::DestroyInspector() {
  if (inspector_manager_ != nullptr) {
    inspector_manager_->DestroyInspector();
  }
}

void QuickjsRuntime::RequestGC() {
  LOGI("RequestGC");
  if (auto rt = getJSRuntime()) {
    LEPUS_RunGC(rt);
  }
}

int64_t QuickjsRuntime::GetCurrentHeapSizeBytes() {
  LEPUSRuntime *quickjs = getJSRuntime();
  // LEPUS_GetHeapSize only reads the current QuickJS heap stats. Keep this path
  // no-GC so active memory queries observe the current state instead of
  // changing it.
  return quickjs ? static_cast<int64_t>(LEPUS_GetHeapSize(quickjs)) : 0;
}

std::shared_ptr<Buffer> QuickjsRuntime::GetBytecode(
    const std::shared_ptr<const Buffer> &buffer, const std::string &source_url,
    int start_line_offset) const {
  std::shared_ptr<Buffer> cache;
#if !defined(LYNX_UNIT_TEST) || !LYNX_UNIT_TEST || \
    defined(QUICKJS_CACHE_UNITTEST)
  if ((runtime::IsKernelJs(source_url) &&
       !tasm::LynxEnv::GetInstance().IsDevToolEnabled() &&
       !GetPageOptions().GetDebuggable()) ||
      GetEnableUserBytecode()) {
    LOGI("using new bytecode");
    auto &instance = cache::JsCacheManager::GetQuickjsInstance();
    auto generator = std::make_unique<cache::QuickjsCacheGenerator>(
        source_url, buffer, start_line_offset);
    auto runtime_delegate = GetRuntimeDelegate();
    cache =
        instance.TryGetCache(source_url, GetBytecodeSourceUrl(), getRuntimeId(),
                             std::move(generator), runtime_delegate);
  } else if (!GetEnableUserBytecode()) {
    cache::JsCacheTracker::OnGetBytecodeDisable(
        getRuntimeId(), JSRuntimeType::quickjs, source_url, false, false);
  }
#endif
  return cache;
}

std::string QuickjsRuntime::AddPrefixToUrlIfNeeded(const std::string &url) {
  // sourceURL must have a prefix when support js debugging.
  if (inspector_manager_ != nullptr) {
    static constexpr char kUrlLynxCore[] = "lynx_core";

    std::string res = inspector_manager_->BuildInspectorUrl(url);
    if (res.find(kUrlLynxCore) == std::string::npos) {
      inspector_manager_->InsertScript(res);
    }
    inspector_manager_->PrepareForScriptEval();
    return res;
  }
  return Runtime::AddPrefixToUrlIfNeeded(url);
}

bool QuickjsRuntime::setPropertyValueGC(Object &object, const char *name,
                                        const Value &value) {
  LEPUSContext *ctx = context_->getContext();
  LEPUSValue obj = QuickjsHelper::objectRef(object);
  LEPUSValue property = valueRef(value);

  if (!name) {
    int tag = 0;  // LEPUS_VALUE_GET_TAG(QuickjsHelper::stringRef(name));
    reportLepusToCStringError(*this, "QuickjsRuntime::setPropertyValue", tag);
    return false;
  }
  int ret = LEPUS_SetPropertyStr(ctx, obj, name, property);
  if (ret == -1) {
    // TODO
    LOGE("setPropertyValue error" << name);
  }
  return true;
}

std::unique_ptr<Runtime> makeQuickJsRuntime() {
  return std::make_unique<QuickjsRuntime>();
}

std::shared_ptr<VMInstance> CreateQuickJsVM(const StartupData *startup_data,
                                            bool sync) {
  return QuickjsRuntime::CreateVM(startup_data, sync);
}

void BindQuickjsVMToCurrentThread(std::shared_ptr<VMInstance> &vm) {
  if (!vm) {
    return;
  }
  QuickjsRuntimeInstance *quickjs_vm =
      static_cast<QuickjsRuntimeInstance *>(vm.get());
  quickjs_vm->AddToIdContainer();
}

LYNX_EXPORT_FOR_DEVTOOL std::unique_ptr<lynx::runtime::profile::RuntimeProfiler>
makeQuickJsRuntimeProfiler(std::shared_ptr<JSIContext> js_context) {
#if ENABLE_TRACE_PERFETTO
  auto vm = js_context->getVM();
  if (vm->GetRuntimeType() == JSRuntimeType::quickjs) {
    auto quickjs_context =
        std::static_pointer_cast<QuickjsContextWrapper>(js_context);
    return std::make_unique<lynx::runtime::profile::QuickjsRuntimeProfiler>(
        quickjs_context);
  }
#endif
  return nullptr;
}

bool QuickjsRuntime::IsJavaScriptBytecode(
    const std::shared_ptr<const Buffer> &buffer) {
  return quickjs::QuickjsBytecodeProvider::IsBytecode(buffer);
}

std::unique_ptr<const PreparedJavaScript>
QuickjsRuntime::PrepareJavaScriptBytecode(
    const std::shared_ptr<const Buffer> &buffer, std::string source_url,
    cache::JsCacheErrorCode &error_code) {
  auto provider = quickjs::QuickjsBytecodeProvider::FromPackedBytecode(buffer);
  if (!provider.has_value()) {
    reportJSIException(BUILD_JSI_NATIVE_EXCEPTION(
        "QuickjsRuntime::prepareJavaScript failed: " + provider.error()));
    error_code = cache::JsCacheErrorCode::BINARY_FORMAT_ERROR;
    return nullptr;
  }
  auto target_sdk_version = provider.value().GetTargetSdkVersion();
  if (target_sdk_version > LYNX_VERSION) {
    reportJSIException(
        BUILD_JSI_NATIVE_EXCEPTION("QuickjsRuntime::prepareJavaScript failed: "
                                   "invalid engine version: " +
                                   target_sdk_version.ToString()));
    error_code = cache::JsCacheErrorCode::TARGET_SDK_MISMATCH;
    return nullptr;
  }
  auto cache = provider.value().GetRawBytecode();
  return std::make_unique<QuickjsJavaScriptPreparation>(
      nullptr, std::move(cache), std::move(source_url), 0);
}

}  // namespace js

}  // namespace runtime
}  // namespace lynx
