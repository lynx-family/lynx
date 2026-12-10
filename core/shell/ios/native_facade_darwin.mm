// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "core/shell/ios/native_facade_darwin.h"
#import <Lynx/LynxError.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxPerformance.h>
#import <Lynx/LynxTemplateBundle.h>
#import <Lynx/LynxTheme.h>
#import "LynxTemplateBundle+Converter.h"

#include "base/include/float_comparison.h"
#include "base/include/string/string_utils.h"
#include "core/renderer/ui_wrapper/common/ios/prop_bundle_darwin.h"

#include "base/include/value/table.h"
#include "core/renderer/dom/ios/lepus_value_converter.h"
#include "core/renderer/template_assembler.h"
#include "core/runtime/lepus/bindings/ios/lynx_lepus_module_darwin.h"

#include "base/trace/native/trace_event.h"
#include "core/renderer/utils/darwin/event_converter_darwin.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/shell/common/shell_trace_event_def.h"

namespace lynx {
namespace shell {

void NativeFacadeDarwin::OnLogContextUpdated(const base::LogContext& context) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  if ([render respondsToSelector:@selector(onLogContextUpdatedWithViewId:engineId:runtimeId:)]) {
    [render onLogContextUpdatedWithViewId:context.view_id
                                 engineId:context.engine_id
                                runtimeId:context.runtime_id];
  }
}

void NativeFacadeDarwin::OnDataUpdated() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, NATIVE_FACADE_DARWIN_ON_DATA_UPDATED);
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onDataUpdated];
}

void NativeFacadeDarwin::OnPageChanged(bool is_first_screen) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, NATIVE_FACADE_DARWIN_ON_PAGE_CHANGED);
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onPageChanged:is_first_screen];
}

void NativeFacadeDarwin::RequestUIMemoryRefresh(int32_t instance_id) {
  id<TemplateRenderCallbackProtocol> render = _render;
  if ([render respondsToSelector:@selector(requestUIMemoryRefresh:)]) {
    [render requestUIMemoryRefresh:instance_id];
  }
}

void NativeFacadeDarwin::OnTasmFinishByNative() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, NATIVE_FACADE_DARWIN_ON_TASM_FINISH_BY_NATIVE);
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onTasmFinishByNative];
}

void NativeFacadeDarwin::OnTemplateLoaded(const std::string& url) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, NATIVE_FACADE_DARWIN_ON_TEMPLATE_LOADED, "url", url);
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onTemplateLoaded:[NSString stringWithUTF8String:url.c_str()]];
}

void NativeFacadeDarwin::OnSSRHydrateFinished(const std::string& url) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, NATIVE_FACADE_DARWIN_ON_SSR_HYDRATE_FINISHED, "url", url);
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onSSRHydrateFinished:[NSString stringWithUTF8String:url.c_str()]];
}

void NativeFacadeDarwin::OnRuntimeReady() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, NATIVE_FACADE_DARWIN_ON_RUNTIME_READY);
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onRuntimeReady];
}

void NativeFacadeDarwin::ReportError(const base::LynxError& error) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  NSMutableDictionary* customInfo = [NSMutableDictionary new];
  for (const auto& [key, value] : error.custom_info_) {
    [customInfo setValue:[NSString stringWithUTF8String:value.c_str()]
                  forKey:[NSString stringWithUTF8String:key.c_str()]];
  }
  std::string level_std_str =
      base::LynxError::GetLevelString(static_cast<int32_t>(error.error_level_));
  NSString* level = [NSString stringWithUTF8String:level_std_str.c_str()];
  LynxError* lynxError =
      [LynxError lynxErrorWithCode:error.error_code_
                           message:[NSString stringWithUTF8String:error.error_message_.c_str()]
                     fixSuggestion:[NSString stringWithUTF8String:error.fix_suggestion_.c_str()]
                             level:level
                        customInfo:customInfo
                      isLogBoxOnly:error.is_logbox_only_ ? YES : NO];
  if (!error.root_cause_.empty()) {
    lynxError.rootCause = [NSString stringWithUTF8String:error.root_cause_.c_str()];
  }
  [render onErrorOccurred:lynxError];
}

// issue: #1510
void NativeFacadeDarwin::OnModuleMethodInvoked(const std::string& module, const std::string& method,
                                               int32_t code) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render didInvokeMethod:[NSString stringWithUTF8String:method.c_str()]
                 inModule:[NSString stringWithUTF8String:module.c_str()]
                errorCode:code];
}

void NativeFacadeDarwin::OnTimingSetup(const lepus::Value& timing_info) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onTimingSetup:lynx::tasm::convertLepusValueToNSObject(timing_info)];
}

void NativeFacadeDarwin::OnTimingUpdate(const lepus::Value& timing_info,
                                        const lepus::Value& update_timing,
                                        const std::string& update_flag) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onTimingUpdate:lynx::tasm::convertLepusValueToNSObject(timing_info)
            updateTiming:lynx::tasm::convertLepusValueToNSObject(update_timing)];
}

void NativeFacadeDarwin::SetEmbeddedTiming(const std::string& timing_key, uint64_t timestamp_us,
                                           const std::string& pipeline_id) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  NSString* pipelineID =
      pipeline_id.empty() ? nil : [NSString stringWithUTF8String:pipeline_id.c_str()];
  [render setTiming:timestamp_us
                key:[NSString stringWithUTF8String:timing_key.c_str()]
         pipelineID:pipelineID];
}

void NativeFacadeDarwin::OnDynamicComponentPerfReady(const lepus::Value& perf_info) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onDynamicComponentPerf:lynx::tasm::convertLepusValueToNSObject(perf_info)];
}

void NativeFacadeDarwin::OnConfigUpdated(const lepus::Value& data) {
  if (!data.IsTable() || data.Table()->size() == 0) {
    return;
  }

  __strong id<TemplateRenderCallbackProtocol> render = _render;
  for (const auto& prop : *(data.Table())) {
    if (!prop.first.IsEqual(tasm::CARD_CONFIG_THEME) || !prop.second.IsTable()) {
      continue;
    }

    LynxTheme* themeConfig = [LynxTheme new];
    for (const auto& sub_prop : *(prop.second.Table())) {
      if (sub_prop.second.IsString()) {
        NSString* key = [NSString stringWithUTF8String:sub_prop.first.c_str()];
        NSString* value = [NSString stringWithUTF8String:sub_prop.second.CString()];
        [themeConfig updateValue:value forKey:key];
      }
    }
    [render setLocalTheme:themeConfig];
  }
}

void NativeFacadeDarwin::OnShouldSendEventToMainThreadChanged(bool enable) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  if ([render respondsToSelector:@selector(onShouldSendEventToMainThreadChanged:)]) {
    [render onShouldSendEventToMainThreadChanged:enable];
  }
}

void NativeFacadeDarwin::OnUpdateDataWithoutChange() {}

void NativeFacadeDarwin::TriggerLepusMethodAsync(const std::string& js_method_name,
                                                 const lepus::Value& args) {
  lynx::runtime::js::TriggerLepusMethodAsync(js_method_name, args, _render);
}

void NativeFacadeDarwin::InvokeUIMethod(const tasm::LynxGetUIResult& ui_result,
                                        const std::string& method,
                                        fml::RefPtr<tasm::PropBundle> params,
                                        runtime::js::ApiCallBack callback) {
#if !defined(OS_OSX)
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  NSString* method_string = [NSString stringWithUTF8String:method.c_str()];
  NSDictionary* params_dict = ((tasm::PropBundleDarwin*)params.get())->dictionary();

  [render invokeUIMethod:method_string
                  params:params_dict
                callback:callback.id()
                  toNode:ui_result.UiImplIds()[0]];
#endif
}

void NativeFacadeDarwin::FlushJSBTiming(runtime::js::NativeModuleInfo timing) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  NSDictionary* info = @{
    @"jsb_module_name" : [NSString stringWithUTF8String:timing.module_name_.c_str()],
    @"jsb_method_name" : [NSString stringWithUTF8String:timing.method_name_.c_str()],
    @"jsb_name" : [NSString stringWithUTF8String:timing.method_first_arg_name_.c_str()],
    // "jsb_protocol_version" web field, lynx default 0.
    @"jsb_protocol_version" : @(0),
    @"jsb_bridgesdk" : @"lynx"
  };
  NSMutableDictionary* invokedInfo = [NSMutableDictionary dictionaryWithDictionary:info];
  [invokedInfo setObject:@(static_cast<int64_t>(timing.status_code_)) forKey:@"jsb_status_code"];
  [render onJSBInvoked:invokedInfo.copy];
  if (timing.status_code_ != runtime::js::NativeModuleStatusCode::SUCCESS) {
    return;
  }
  NSDictionary* timing_info = @{
    @"perf" : @{
      @"jsb_call" : @(timing.jsb_call_),
      @"jsb_func_call" : @(timing.jsb_func_call_),
      @"jsb_func_convert_params" : @(timing.jsb_func_convert_params_),
      @"jsb_func_platform_method" : @(timing.jsb_func_platform_method_),
      @"jsb_callback_thread_switch" : @(timing.jsb_callback_thread_switch_),
      @"jsb_callback_thread_switch_waiting" : @(timing.jsb_callback_thread_switch_waiting_),
      @"jsb_callback_call" : @(timing.jsb_callback_call_),
      @"jsb_callback_convert_params" : @(timing.jsb_callback_convert_params_),
      @"jsb_callback_invoke" : @(timing.jsb_callback_invoke_),
      @"jsb_func_call_start" : @(timing.jsb_func_call_start_),
      @"jsb_func_call_end" : @(timing.jsb_func_call_end_),
      @"jsb_callback_thread_switch_start" : @(timing.jsb_callback_thread_switch_start_),
      @"jsb_callback_thread_switch_end" : @(timing.jsb_callback_thread_switch_end_),
      @"jsb_callback_call_start" : @(timing.jsb_callback_call_start_),
      @"jsb_callback_call_end" : @(timing.jsb_callback_call_end_),
    },
    @"info" : info
  };
  [render onCallJSBFinished:timing_info];
}

void NativeFacadeDarwin::OnTemplateBundleReady(tasm::LynxTemplateBundle bundle) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  LynxTemplateBundle* templateBundle = ConstructTemplateBundleFromNative(std::move(bundle));
  [render onTemplateBundleReady:templateBundle];
}

void NativeFacadeDarwin::OnReceiveMessageEvent(fml::RefPtr<runtime::MessageEvent> event) {
  if (event->IsSendingToDevTool()) {
    __strong id<TemplateRenderCallbackProtocol> render = _render;
    [render
        onReceiveMessageEvent:tasm::darwin::EventConverterDarwin::ConverMessageEventToNSDictionary(
                                  *event)];
  } else {
    // TODO(songshourui.null): impl this after UIContext is supported.
  }
}

void NativeFacadeDarwin::OnEventCapture(long target_id, bool is_catch, int64_t event_id) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onEventCapture:target_id withEventCatch:is_catch andEventID:event_id];
}

void NativeFacadeDarwin::OnEventBubble(long target_id, bool is_catch, int64_t event_id) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onEventBubble:target_id withEventCatch:is_catch andEventID:event_id];
}

void NativeFacadeDarwin::OnEventFire(long target_id, bool is_stop, int64_t event_id) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onEventFire:target_id withEventStop:is_stop andEventID:event_id];
}

void NativeFacadeDarwin::OnLynxEvent(const lepus::Value& event_detail) {
  __strong id<TemplateRenderCallbackProtocol> render = _render;
  [render onLynxEventWithDictionary:lynx::tasm::convertLepusValueToNSObject(event_detail)];
}

void NativeFacadeDarwin::StartRecording(const lepus::Value& value) {}

void NativeFacadeDarwin::StopRecording(const lepus::Value& value) {}

}  // namespace shell
}  // namespace lynx
